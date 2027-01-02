import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { emptyMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import type { CompositionData, StageNodeData } from '../../shared/project-schema/authoring-spatial';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { stageParameterPaths } from '../../shared/project-schema/stage-node-attachments';
import { CompositionEditor } from '@/editors/stages/CompositionEditor';
import { MotionTrackPresetEditor } from '@/editors/stages/MotionTrackTimeline';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { materialRecordSchema } from '../../shared/project-schema/authoring-records';
import {
  decodeSparseRecordYaml,
  encodeSparseRecordYaml,
} from '../../shared/project-workspace/sparse-record-yaml-source';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { resolveSaveUnitForTab } from '@/project/save-unit-registry';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import { useEffect } from 'react';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { AppliedPreviewDocumentResult } from '../../shared/focused-preview-contracts';
import type { StageViewportEditConfig } from '../../shared/preview-protocol';
import type { StageOverlayRetirement } from '@/preview/focused-preview-coordinator';
import { dispatchStageViewportEvent } from '@/preview/stage-viewport-events';
import { StageViewportTransactionQueue } from '@/preview/stage-viewport-transaction';
import {
  bindingTargets,
  responseMappingTargets,
  commitCompositionData,
  handleEligible,
  initialValue,
  inputKinds,
  defaultType,
  valueMatches,
} from '@/editors/stages/composition-contract-editing';

const preview = vi.hoisted(() => ({
  inputs: null as unknown,
  configure: vi
    .fn<(config: StageViewportEditConfig | null) => Promise<void>>()
    .mockResolvedValue(undefined),
  clear: vi.fn().mockResolvedValue(undefined),
  finish: vi.fn().mockResolvedValue(undefined),
}));
vi.mock('@/preview/DerivedPreviewPane', () => {
  let committed: AppliedPreviewDocumentResult | null = null;
  const lease = {
    leaseId: 'composition-lease',
    committedFocusedResult: () => committed,
    send: (action: (controller: unknown) => Promise<unknown>) =>
      action({
        setStageViewportEdit: preview.configure,
        clearStageViewportOverlays: preview.clear,
        finishStageViewportDrag: preview.finish,
        isFocusedControllerActive: () => false,
        setFocusedPreviewSampleTime: vi.fn().mockResolvedValue(undefined),
      }),
  } as unknown as PreviewHostLease;
  return {
    DerivedPreviewPane: ({
      inputs,
      onLease,
      onFocusedDocumentApplied,
      prepareOverlayRetirement,
    }: {
      inputs: unknown;
      onLease: (lease: PreviewHostLease) => void;
      onFocusedDocumentApplied: (result: AppliedPreviewDocumentResult) => void;
      prepareOverlayRetirement: (revision: number) => StageOverlayRetirement | undefined;
    }) => {
      preview.inputs = inputs;
      const instance = useProjectStore((state) => state.projectInstanceId);
      const revision = useProjectStore((state) => state.projectRevision);
      useEffect(() => {
        onLease(lease);
      }, [onLease]);
      useEffect(() => {
        const working = useCommandStore.getState().nativeWorkingRevision;
        if (working !== null) prepareOverlayRetirement(working)?.acknowledge();
        committed = {
          disposition: 'applied',
          projectInstanceId: instance!,
          kind: 'composition-preview',
          recordId: 'panel',
          revision: `sha256:${revision.toString(16).padStart(64, '0')}`,
          resourceStageGeneration: revision,
          sampleGeneration: revision + 1,
        };
        onFocusedDocumentApplied(committed);
      }, [instance, revision, inputs, onFocusedDocumentApplied, prepareOverlayRetirement]);
      return <div>Native composition preview</div>;
    },
  };
});

const tab = {
  id: 'tab:composition-detail:compositions:panel',
  title: 'Panel',
  editorType: 'composition-detail',
  resource: {
    kind: 'record' as const,
    stableId: 'record:compositions:panel',
    collection: 'compositions',
    entityId: 'panel',
  },
};

/** Opens the source menu of a field on the selected Node and lists the inputs that fit it. */
async function inputChoices(path: string) {
  const field = document.querySelector(`[data-parameter="${path}"]`)!;
  fireEvent.click(field.querySelector('[data-parameter-menu]')!);
  fireEvent.click(await screen.findByRole('menuitem', { name: 'Bind Composition Input' }));
  const items = await waitFor(() => {
    const menus = screen.getAllByRole('menu');
    expect(menus.length).toBeGreaterThan(1);
    return within(menus.at(-1)!).getAllByRole('menuitem');
  });
  return items;
}
async function bindField(path: string, input: string) {
  const items = await inputChoices(path);
  fireEvent.click(items.find((item) => item.textContent === input)!);
}

describe('basic Composition editor', () => {
  afterEach(() => {
    Reflect.deleteProperty(window.noveltea, 'nativeProjectInspectModelAsset');
    useWorkbenchStore.getState().resetWorkbench();
    useProjectStore.getState().clearProject();
    useCommandStore.getState().resetCommandHistory();
    useDraftDirtyStore.getState().resetDraftDirty();
    preview.configure.mockClear();
  });

  it('edits a scalar speech-reactive material parameter in the Composition save unit', async () => {
    const project = createAuthoringProject();
    project.materials.driven = materialRecordSchema.parse(
      decodeSparseRecordYaml(
        'materials',
        `id: driven
label: Driven
data:
  base: {kind: preset, preset: engine-2d}
  displayName: Driven
  shader:
    fragment: {kind: project, path: shaders/driven.fs.sc}
  parameters:
    u_strength: {type: float, value: 0.25}
  textures: {}
`,
      ),
    );
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'first',
            materialApplication: {
              material: { $ref: { collection: 'materials', id: 'driven' } },
              parameters: {},
              textures: {},
            },
            reactiveDrivers: [
              {
                type: 'speech-reactive',
                property: 'materialParameter',
                parameter: 'u_strength',
                amplitude: 0.5,
              },
            ],
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'first' }));
    const amplitude = screen.getByLabelText('Amplitude');
    fireEvent.change(amplitude, { target: { value: '0.75' } });
    fireEvent.blur(amplitude);
    const read = () =>
      useProjectStore.getState().admittedProject?.compositions.panel?.data.nodes[0]
        ?.reactiveDrivers?.[0];
    await waitFor(() => expect(read()).toMatchObject({ amplitude: 0.75, parameter: 'u_strength' }));
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'record:compositions:panel',
    );
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()).toMatchObject({ amplitude: 0.5 });
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()).toMatchObject({ amplitude: 0.75 });
  });

  it('rejects a compensated pivot gesture when either authored field is input-bound', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        inputs: {
          offset: { type: 'vec2', default: [0, 0] },
          origin: { type: 'vec2', default: [0, 0] },
        },
        nodes: [
          { id: 'position-bound', bindings: { 'transform.position': 'offset' } },
          { id: 'pivot-bound', bindings: { 'transform.pivot': 'origin' } },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    const queue = new StageViewportTransactionQueue('panel', undefined, undefined, 'compositions');
    try {
      for (const id of ['position-bound', 'pivot-bound']) {
        const drag = queue.begin([id], id);
        expect(drag).not.toBeNull();
        expect(await drag!.commit({ position: [5, 6, 0], pivot: [5, 6, 0] })).toMatchObject({
          ok: false,
        });
      }
      expect(useCommandStore.getState().history.entries).toHaveLength(0);
      expect(useProjectStore.getState().admittedProject?.compositions.panel).toEqual(
        project.compositions.panel,
      );
    } finally {
      queue.dispose();
    }
  });

  it('authors inline motion in the Composition and inspects a referenced preset without changing it', async () => {
    const project = createAuthoringProject();
    project['motion-tracks'].bob = {
      id: 'bob',
      label: 'Bob',
      data: {
        kind: 'motion-track',
        durationMs: 1000,
        root: {
          type: 'keyframes',
          durationMs: 1000,
          target: 'self',
          property: 'position',
          frames: [{ timeMs: 0, value: [0, 0, 0] }],
        },
      },
    };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'first',
            motion: [
              {
                id: 'bob',
                track: {
                  kind: 'record',
                  track: { $ref: { collection: 'motion-tracks', id: 'bob' } },
                },
              },
            ],
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    const view = render(<CompositionEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Bob · read-only' }));
    fireEvent.click(screen.getByRole('button', { name: 'Segment tree' }));
    expect(screen.getByRole('button', { name: 'Add keyframe' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Open preset' })).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Open preset' }));
    const presetTab =
      useWorkbenchStore.getState().tabsById['tab:motion-track-detail:motion-tracks:bob']!;
    expect(presetTab.editorType).toBe('motion-track-detail');
    fireEvent.click(screen.getByRole('button', { name: 'Add track' }));
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.compositions.panel?.data.motionTracks,
      ).toHaveLength(1),
    );
    expect(useProjectStore.getState().admittedProject?.['motion-tracks'].bob).toEqual(
      project['motion-tracks'].bob,
    );
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'record:compositions:panel',
    );
    const compositionBefore = useProjectStore.getState().admittedProject?.compositions.panel;
    view.unmount();
    render(<MotionTrackPresetEditor tab={presetTab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Segment tree' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add keyframe' }));
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.['motion-tracks'].bob?.data.root,
      ).toMatchObject({ frames: [{ timeMs: 0 }, { timeMs: 1 }] }),
    );
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'record:motion-tracks:bob',
    );
    expect(useProjectStore.getState().admittedProject?.compositions.panel).toEqual(
      compositionBefore,
    );
  });

  it('commits standalone viewport moves, rotation, scale, groups and bounds to the Composition save unit only', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          { id: 'first', bounds: { x: 0, y: 0, width: 10, height: 10 } },
          { id: 'second' },
          { id: 'nested', composition: { $ref: { collection: 'compositions', id: 'child' } } },
        ],
      },
    };
    project.compositions.child = {
      id: 'child',
      label: 'Child',
      data: {
        kind: 'composition',
        nodes: [{ id: 'private' }],
      },
    };
    project.stages.panel = {
      id: 'panel',
      label: 'Same ID Stage',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [{ id: 'first' }],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'first' }));
    await waitFor(() =>
      expect(preview.configure.mock.calls.at(-1)?.[0]).toMatchObject({
        ownerKind: 'composition-preview',
        recordId: 'panel',
        nodePath: ['first'],
      }),
    );
    const config = () => preview.configure.mock.calls.at(-1)![0]!;
    const emit = (
      dragId: string,
      event:
        | Omit<
            Extract<
              import('../../shared/preview-protocol').StageViewportDragEvent,
              { phase: 'begin' }
            >,
            'version' | 'type' | 'routeId' | 'configurationId' | 'dragId'
          >
        | Record<string, unknown>,
    ) =>
      dispatchStageViewportEvent(config().routeId, {
        version: 1,
        type: 'stage-viewport-drag',
        routeId: config().routeId,
        configurationId: config().configurationId,
        dragId,
        ...event,
      } as import('../../shared/preview-protocol').StageViewportDragEvent);
    const nodes = () => useProjectStore.getState().admittedProject!.compositions.panel!.data.nodes;
    async function gesture(
      id: string,
      begin: Record<string, unknown>,
      release: Record<string, unknown>,
    ) {
      await act(() => emit(id, { phase: 'begin', ...begin }));
      await act(async () => emit(id, { phase: 'release', ...release }));
    }
    await gesture('move', { nodePath: ['first'] }, { position: [12, 34, 0] });
    await waitFor(() => expect(nodes()[0]?.transform?.position).toEqual([12, 34, 0]));
    fireEvent.click(screen.getByRole('button', { name: 'rotate' }));
    await waitFor(() => expect(config().tool).toBe('rotate'));
    await gesture('rotate', { nodePath: ['first'] }, { transform: { rotationDeg: [0, 0, 45] } });
    await waitFor(() => expect(nodes()[0]?.transform?.rotationDeg).toEqual([0, 0, 45]));
    fireEvent.click(screen.getByRole('button', { name: 'scale' }));
    await waitFor(() => expect(config().tool).toBe('scale'));
    await gesture('scale', { nodePath: ['first'] }, { transform: { scale: [2, 2, 1] } });
    await waitFor(() => expect(nodes()[0]?.transform?.scale).toEqual([2, 2, 1]));
    expect(screen.queryByRole('button', { name: /^pivot$/i })).toBeNull();
    fireEvent.click(screen.getByRole('button', { name: 'Pivot Edit' }));
    await waitFor(() => expect(config().pivotEdit).toBe(true));
    await gesture(
      'pivot',
      { nodePath: ['first'] },
      { transform: { position: [16, 38, 0], pivot: [2, 2, 0] } },
    );
    await waitFor(() =>
      expect(nodes()[0]?.transform).toMatchObject({ position: [16, 38, 0], pivot: [2, 2, 0] }),
    );
    fireEvent.click(screen.getByRole('button', { name: 'move' }));
    await gesture(
      'group',
      { nodePaths: [['first'], ['second']], intentKind: 'group' },
      {
        intent: {
          kind: 'group',
          transforms: [
            { nodePath: ['first'], transform: { position: [20, 30, 0] } },
            { nodePath: ['second'], transform: { position: [8, 9, 0] } },
          ],
        },
      },
    );
    await waitFor(() => expect(nodes()[1]?.transform?.position).toEqual([8, 9, 0]));
    await gesture(
      'bounds',
      { nodePath: ['first'], intentKind: 'bounds' },
      {
        intent: { kind: 'bounds', bounds: { x: 0, y: 0, width: 20, height: 30 } },
      },
    );
    await waitFor(() => expect(nodes()[0]?.bounds?.width).toBe(20));
    await gesture(
      'private',
      { nodePath: ['nested', 'composition:', 'private'] },
      { position: [99, 99, 0] },
    );
    expect(useProjectStore.getState().admittedProject?.compositions.child).toEqual(
      project.compositions.child,
    );
    expect(useProjectStore.getState().admittedProject?.stages.panel).toEqual(project.stages.panel);
    expect(useCommandStore.getState().history.entries).toHaveLength(6);
    expect(
      useCommandStore
        .getState()
        .history.entries.every((entry) => entry.originSaveUnitId === 'record:compositions:panel'),
    ).toBe(true);
    act(() => {
      emit('stale', { phase: 'begin', nodePath: ['first'] });
      useCommandStore.setState({
        nativeWorkingRevision: useCommandStore.getState().nativeWorkingRevision! + 1,
      });
      emit('stale', { phase: 'release', position: [99, 99, 0] });
    });
    expect(nodes()[0]?.transform?.position).toEqual([20, 30, 0]);
    expect(useCommandStore.getState().history.entries).toHaveLength(6);
  });

  it('applies local and nested surface exports as one undoable Composition contract', async () => {
    const project = createAuthoringProject();
    project.materials.water = {
      id: 'water',
      label: 'Water',
      data: defaultMaterialData('Water', 'simulation-shallow-water'),
    };
    const surface = {
      material: emptyMaterialApplication('water'),
      resolution: { width: 64, height: 64 },
    };
    project.compositions.child = {
      id: 'child',
      label: 'Child',
      data: {
        kind: 'composition',
        nodes: [
          { id: 'private-pond', simulationSurface: surface },
          { id: 'private-only', simulationSurface: surface },
        ],
        surfaces: { water: { node: 'private-pond' } },
      },
    };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          { id: 'pond', simulationSurface: surface },
          { id: 'mount', composition: { $ref: { collection: 'compositions', id: 'child' } } },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.click(screen.getByText('Composition Contract'));
    for (const value of ['local', 'alias']) {
      fireEvent.change(screen.getByRole('textbox', { name: 'New surface export name' }), {
        target: { value },
      });
      fireEvent.click(screen.getByRole('button', { name: 'Add surface export' }));
    }
    const rename = screen.getByRole('textbox', { name: 'Export name for alias' });
    fireEvent.change(rename, { target: { value: 'remote' } });
    fireEvent.blur(rename);
    screen.getByRole('combobox', { name: 'Surface for remote' }).focus();
    await userEvent.keyboard('{ArrowDown}');
    expect(screen.queryByRole('option', { name: /private/ })).toBeNull();
    await userEvent.click(await screen.findByRole('option', { name: 'mount · water' }));
    fireEvent.click(screen.getByRole('button', { name: 'Apply contract' }));
    const exports = () =>
      useProjectStore.getState().admittedProject?.compositions.panel?.data.surfaces;
    const expected = { local: { node: 'pond' }, remote: { node: 'mount', export: 'water' } };
    await waitFor(() => expect(exports()).toEqual(expected));
    const record = useProjectStore.getState().admittedProject?.compositions.panel;
    expect(
      decodeSparseRecordYaml('compositions', encodeSparseRecordYaml('compositions', record)),
    ).toMatchObject({ data: { surfaces: expected } });
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(exports()).toBeUndefined();
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(exports()).toEqual(expected);
  });

  it('authors a typed input, direct handle, signal and payload from the contract and the field', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'root',
            bounds: { x: 0, y: 0, width: 10, height: 10 },
            inputRegion: { shape: 'bounds' },
          },
        ],
      },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'mount',
            composition: {
              $ref: { collection: 'compositions', id: 'panel' },
            },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.click(screen.getByText('Composition Contract'));
    fireEvent.change(screen.getByRole('textbox', { name: 'New input name' }), {
      target: { value: 'offset' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add input' }));
    fireEvent.click(screen.getByText('offset · boolean'));
    const kind = screen.getByRole('combobox', { name: 'offset type' });
    expect(Array.from((kind as HTMLSelectElement).options, (option) => option.value)).toEqual([
      ...inputKinds,
    ]);
    fireEvent.change(kind, { target: { value: 'vec2' } });
    const handle = screen.getByRole('checkbox', { name: 'offset viewport handle' });
    expect(handle).toBeDisabled();
    const value = screen.getByRole('textbox', { name: 'offset default' });
    fireEvent.change(value, { target: { value: '4, 8' } });
    fireEvent.blur(value);
    fireEvent.click(screen.getByRole('button', { name: 'root' }));
    expect(screen.queryByRole('textbox', { name: 'New input name' })).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Apply contract' }));
    await waitFor(() => expect(useCommandStore.getState().history.entries).toHaveLength(1));
    await bindField('transform.position', 'offset');
    await waitFor(() => expect(useCommandStore.getState().history.entries).toHaveLength(2));
    fireEvent.click(screen.getByRole('button', { name: 'Composition: Panel' }));
    expect(screen.getByRole('checkbox', { name: 'offset viewport handle' })).toBeEnabled();
    fireEvent.click(screen.getByRole('checkbox', { name: 'offset viewport handle' }));
    fireEvent.change(screen.getByRole('textbox', { name: 'New signal name' }), {
      target: { value: 'clicked' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add signal' }));
    fireEvent.change(screen.getByRole('textbox', { name: 'New signal field name' }), {
      target: { value: 'point' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add field' }));
    fireEvent.change(screen.getByRole('combobox', { name: 'point signal type' }), {
      target: { value: 'vec2' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'root' }));
    fireEvent.change(screen.getByRole('combobox', { name: 'Emitted signal' }), {
      target: { value: 'clicked' },
    });
    fireEvent.change(screen.getByRole('combobox', { name: 'point signal source' }), {
      target: { value: 'offset' },
    });
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    expect(
      useDraftDirtyStore.getState().entriesByKey[tab.id + ':composition-contract']?.dirty,
    ).toBe(true);
    fireEvent.click(screen.getByRole('button', { name: 'Apply contract' }));
    await waitFor(() => expect(useCommandStore.getState().history.entries).toHaveLength(3));
    const admitted = useProjectStore.getState().admittedProject!;
    expect(admitted.compositions.panel?.data).toMatchObject({
      inputs: { offset: { type: 'vec2', default: [4, 8], viewportHandle: true } },
      signals: { clicked: { point: { type: 'vec2' } } },
      nodes: [
        {
          id: 'root',
          bindings: { 'transform.position': 'offset' },
          inputRegion: { signal: { name: 'clicked', payload: { point: { input: 'offset' } } } },
        },
      ],
    });
    expect(admitted.stages.hall).toEqual(project.stages.hall);
    expect(useCommandStore.getState().history.entries[0]?.originSaveUnitId).toBe(
      'record:compositions:panel',
    );
    await waitFor(() =>
      expect(
        useDraftDirtyStore.getState().entriesByKey[tab.id + ':composition-contract'],
      ).toBeUndefined(),
    );
    for (let edit = 0; edit < 3; edit += 1)
      await act(async () => {
        expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      });
    expect(useProjectStore.getState().admittedProject?.compositions.panel?.data).toEqual(
      project.compositions.panel.data,
    );
  });

  it('rejects non-invertible handles and stale contract drafts without overwriting a concurrent edit', async () => {
    const project = createAuthoringProject();
    const base = { kind: 'composition' as const, nodes: [{ id: 'root' }] };
    project.compositions.panel = { id: 'panel', label: 'Panel', data: base };
    admitNativeRendererCommandFixture(project);
    const invalid = {
      ...base,
      inputs: {
        offset: {
          type: 'vec2' as const,
          default: [0, 0] as [number, number],
          viewportHandle: true,
        },
      },
    };
    expect(handleEligible(invalid, 'offset', invalid.inputs.offset)).toBe(false);
    await expect(commitCompositionData('panel', base, invalid, 'Invalid handle')).rejects.toThrow(
      'Viewport handle',
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
    const first = { ...base, inputs: { enabled: { type: 'boolean' as const, default: true } } };
    await commitCompositionData('panel', base, first, 'External edit');
    await expect(
      commitCompositionData('panel', base, { ...base, signals: { clicked: {} } }, 'Stale draft'),
    ).rejects.toThrow('changed');
    expect(useProjectStore.getState().admittedProject?.compositions.panel?.data).toEqual(first);
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
  });

  it('provides defaults for all scalar and vector kinds and requires actual resource records', () => {
    const project = createAuthoringProject();
    for (const kind of inputKinds) {
      const type = defaultType(kind);
      const value = initialValue(type, project);
      expect(valueMatches(type, value, project)).toBe(
        !['asset', 'animation', 'material', 'motion-track', 'text-style'].includes(kind),
      );
    }
  });

  it('authors a closed Text Style input and selects only permitted preview values', async () => {
    const project = createAuthoringProject();
    project.typography = {
      fontFamilies: {},
      fallbackFontStack: [],
      styles: {
        normal: { fontFamily: 'sys' },
        accent: { size: 32 },
        outside: { size: 40 },
      },
    };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'caption',
            text: {
              content: { markup: 'plain', source: { kind: 'inline', text: 'Sample' } },
              bounds: { x: 0, y: 0, width: 300, height: 100 },
            },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.click(screen.getByText('Composition Contract'));
    fireEvent.change(screen.getByRole('textbox', { name: 'New input name' }), {
      target: { value: 'appearance' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Add input' }));
    fireEvent.click(screen.getByText('appearance · boolean'));
    fireEvent.change(screen.getByRole('combobox', { name: 'appearance type' }), {
      target: { value: 'text-style' },
    });
    fireEvent.click(screen.getByRole('checkbox', { name: 'normal' }));
    fireEvent.change(screen.getByRole('combobox', { name: 'appearance default' }), {
      target: { value: 'normal' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Apply contract' }));
    await waitFor(() => expect(useCommandStore.getState().history.entries).toHaveLength(1));
    fireEvent.click(screen.getByRole('button', { name: 'caption' }));
    await bindField('text.style', 'appearance');
    await waitFor(() => expect(useCommandStore.getState().history.entries).toHaveLength(2));
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.compositions.panel?.data.inputs?.appearance,
      ).toMatchObject({
        type: 'text-style',
        allowedStyles: ['accent', 'normal'],
        default: { kind: 'text-style', id: 'normal' },
      }),
    );
    expect(
      useProjectStore.getState().admittedProject?.compositions.panel?.data.nodes[0]?.bindings,
    ).toEqual({ 'text.style': 'appearance' });
    fireEvent.click(screen.getByRole('button', { name: 'Composition: Panel' }));
    const input = screen.getByRole('combobox', { name: 'appearance' });
    expect(
      Array.from((input as HTMLSelectElement).options, (option) => option.value),
    ).not.toContain('outside');
    fireEvent.change(input, { target: { value: 'accent' } });
    expect(preview.inputs).toMatchObject({
      testInputs: { appearance: { kind: 'text-style', id: 'accent' } },
    });
  });

  it('binds a numeric input to a logical Model morph with Undo and Redo', async () => {
    const project = createAuthoringProject();
    project.assets.hero = {
      id: 'hero',
      label: 'Hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/hero.glb' },
        aliases: [],
        imageMetadata: null,
        modelBindings: [
          { kind: 'morph', bindingKey: 'smile', target: { name: 'Smile' } },
          { kind: 'clip', bindingKey: 'idle', clip: { name: 'Idle' } },
        ],
      },
    };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [{ id: 'root', model: { asset: { $ref: { collection: 'assets', id: 'hero' } } } }],
        inputs: { emotion: { type: 'number', default: 0.5 } },
      },
    };
    admitNativeRendererCommandFixture(project);
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async () => ({ ok: false, diagnostics: [] })),
    });
    render(<CompositionEditor tab={tab} />);
    fireEvent.change(screen.getByRole('combobox', { name: 'Preview space' }), {
      target: { value: 'world-3d' },
    });
    fireEvent.click(screen.getByText('Composition Contract'));
    fireEvent.click(screen.getByRole('button', { name: 'root' }));
    expect(document.querySelector('[data-parameter="model.morphWeight.idle"]')).toBeNull();
    await bindField('model.morphWeight.smile', 'emotion');
    const read = () =>
      useProjectStore.getState().admittedProject!.compositions.panel!.data.nodes[0]?.bindings;
    await waitFor(() => expect(read()).toEqual({ 'model.morphWeight.smile': 'emotion' }));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()).toBeUndefined();
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()).toEqual({ 'model.morphWeight.smile': 'emotion' });
  });

  it('attaches a Node to a binding or bone of its parent Model and reports a stale binding', async () => {
    const project = createAuthoringProject();
    project.assets.hero = {
      id: 'hero',
      label: 'Hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/hero.vrm' },
        aliases: [],
        imageMetadata: null,
        modelBindings: [
          { bindingKey: 'grip', kind: 'node', scene: { name: 'Main' }, path: [{ name: 'Hand' }] },
        ],
      },
    };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'root',
            model: { asset: { $ref: { collection: 'assets', id: 'hero' } } },
            children: [{ id: 'lantern', modelSocket: { binding: 'removed' } }],
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async () => ({
        ok: true,
        diagnostics: [],
        model: {
          sourceRevision: 'sha256:' + 'a'.repeat(64),
          defaultScene: 0,
          scenes: [{ name: 'Main', roots: [0] }],
          nodes: [
            {
              name: 'Hand',
              children: [],
              mesh: null,
              camera: null,
              decomposable: true,
              textureMaterials: [],
            },
          ],
          humanoid: { bones: { rightHand: 0 }, restHipsHeight: 1 },
          clips: [],
          cameras: [],
          materials: [],
          images: [],
          dependencies: [],
          bindings: [{ bindingKey: 'grip', kind: 'node', resolvedIndex: 0, resolvedScene: 0 }],
        },
      })),
    });
    render(<CompositionEditor tab={tab} />);
    fireEvent.change(screen.getByRole('combobox', { name: 'Preview space' }), {
      target: { value: 'world-3d' },
    });
    expect(screen.getByLabelText(/no Node binding or bone named removed/)).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'lantern' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('removed');
    const read = () =>
      useProjectStore.getState().admittedProject!.compositions.panel!.data.nodes[0]!.children![0]!
        .modelSocket;
    const user = userEvent.setup({ delay: null });
    const choose = async (option: RegExp) => {
      fireEvent.click(screen.getByRole('combobox', { name: 'Attach to Model Node' }));
      const list = await screen.findByRole('listbox');
      await user.click(within(list).getByRole('option', { name: option }));
    };
    await choose(/^grip/);
    await waitFor(() => expect(read()).toEqual({ binding: 'grip' }));
    expect(screen.getByLabelText('Follows grip')).toBeInTheDocument();
    await choose(/rightHand/);
    await waitFor(() => expect(read()).toEqual({ bone: 'rightHand' }));
    await choose(/^None$/);
    await waitFor(() => expect(read()).toBeUndefined());
  });

  it('authors explicit humanoid gaze and IK in the Composition save unit', async () => {
    const project = createAuthoringProject();
    project.assets.hero = {
      id: 'hero',
      label: 'Hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/hero.vrm' },
        aliases: [],
        imageMetadata: null,
      },
    };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [{ id: 'root', model: { asset: { $ref: { collection: 'assets', id: 'hero' } } } }],
      },
    };
    admitNativeRendererCommandFixture(project);
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async () => ({
        ok: true,
        diagnostics: [],
        model: {
          sourceRevision: 'sha256:' + 'a'.repeat(64),
          defaultScene: 0,
          scenes: [{ name: 'Main', roots: [0] }],
          nodes: ['Start', 'Middle', 'End'].map((name, i) => ({
            name,
            children: i < 2 ? [i + 1] : [],
            mesh: null,
            camera: null,
            decomposable: true,
            textureMaterials: [],
          })),
          humanoid: { bones: { head: 2 }, restHipsHeight: 1 },
          meta: { name: 'Hero', version: '1', authors: [], licenseUrl: 'https://example.com' },
          clips: [],
          cameras: [],
          materials: [],
          images: [],
          dependencies: [],
          bindings: [],
        },
      })),
    });
    render(<CompositionEditor tab={tab} />);
    fireEvent.change(screen.getByRole('combobox', { name: 'Preview space' }), {
      target: { value: 'world-3d' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'root' }));
    const read = () =>
      useProjectStore.getState().admittedProject!.compositions.panel!.data.nodes[0]!.model!;
    const initial = structuredClone(read());
    const user = userEvent.setup({ delay: null });
    const chooseCombo = async (
      scope: Pick<typeof screen, 'getByRole'>,
      label: string,
      option: string,
    ) => {
      fireEvent.click(scope.getByRole('combobox', { name: label }));
      await user.click(await screen.findByRole('option', { name: option }));
    };
    const historyBefore = useCommandStore.getState().history.entries.length;
    await screen.findByRole('button', { name: /Humanoid \(Gaze \/ IK \/ Spring\)/i });
    fireEvent.click(screen.getByRole('button', { name: /Humanoid \(Gaze \/ IK \/ Spring\)/i }));
    const gaze = within(screen.getByRole('group', { name: 'Authoritative gaze' }));
    await chooseCombo(gaze, 'Target', 'World point');
    fireEvent.change(gaze.getByLabelText('World point X'), { target: { value: '2' } });
    await waitFor(() => expect(read().gaze).toEqual({ kind: 'worldPoint', position: [2, 0, 0] }));
    await waitFor(() => expect(screen.getByRole('button', { name: 'Add chain' })).toBeEnabled());
    fireEvent.click(screen.getByRole('button', { name: 'Add chain' }));
    const chain = within(screen.getByRole('group', { name: 'Chain 1' }));
    await chooseCombo(chain, 'Binding', 'Explicit Model Nodes');
    for (const [label, value] of [
      ['Start node', 'Start'],
      ['Middle node', 'Middle'],
      ['End node', 'End'],
    ])
      await chooseCombo(chain, label!, value!);
    fireEvent.change(chain.getByLabelText('Weight'), { target: { value: '0.5' } });
    fireEvent.change(chain.getByLabelText('Twist angle (degrees)'), { target: { value: '30' } });
    fireEvent.change(chain.getByLabelText('Soften'), { target: { value: '0.8' } });
    fireEvent.click(chain.getByRole('switch', { name: 'Pole vector (unit length)' }));
    expect(screen.queryByRole('button', { name: 'Apply IK' })).not.toBeInTheDocument();
    await waitFor(() =>
      expect(read().ik).toMatchObject([
        {
          binding: { start: 'Start', mid: 'Middle', end: 'End' },
          target: { kind: 'worldPoint', position: [0, 0, 0] },
          weight: 0.5,
          twistAngleDeg: 30,
          soften: 0.8,
          poleVector: [0, 0, 1],
        },
      ]),
    );
    const final = structuredClone(read());
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'record:compositions:panel',
    );
    const steps = useCommandStore.getState().history.entries.length - historyBefore;
    expect(steps).toBeGreaterThanOrEqual(2);
    for (let i = 0; i < steps; i++)
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()).toEqual(initial);
    for (let i = 0; i < steps; i++)
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()).toEqual(final);
  });

  it('binds kind-compatible Light inputs through Composition-owned history', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [{ id: 'root', light: { kind: 'spot' } }],
        inputs: { brightness: { type: 'number', default: 1.5 } },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.change(screen.getByRole('combobox', { name: 'Preview space' }), {
      target: { value: 'world-3d' },
    });
    fireEvent.click(screen.getByText('Composition Contract'));
    fireEvent.click(screen.getByRole('button', { name: 'root' }));
    for (const path of ['light.range', 'light.innerConeAngleDeg', 'light.outerConeAngleDeg'])
      expect(document.querySelector(`[data-parameter="${path}"]`)).toBeTruthy();
    expect(document.querySelector('[data-parameter="light.groundColor"]')).toBeNull();
    await bindField('light.intensity', 'brightness');
    const data = () => useProjectStore.getState().admittedProject!.compositions.panel!.data;
    await waitFor(() =>
      expect(data().nodes[0]?.bindings).toEqual({ 'light.intensity': 'brightness' }),
    );
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'record:compositions:panel',
    );
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(data().nodes[0]?.bindings).toBeUndefined();
  });

  it('offers only the Stage parameters that the bound node can carry', () => {
    const targets = bindingTargets(
      { id: 'root', flatten: true },
      { type: 'number', default: 0 },
      createAuthoringProject(),
    );
    expect(targets).toContain('compositing.blurRadius');
    expect(targets.filter((path) => /^(compositing\.mask|deformation)/u.test(path))).toEqual([]);
  });

  it('binds a color input to emission tint and nothing else', () => {
    const targets = (type: 'color' | 'number', compositing: object) =>
      bindingTargets(
        { id: 'root', flatten: true, compositing },
        { type } as Parameters<typeof bindingTargets>[1],
        createAuthoringProject(),
      ).filter((path) => path.startsWith('compositing.'));
    expect(targets('color', { emission: {} })).toEqual(['compositing.emission.tint']);
    expect(targets('number', { emission: {} })).toContain('compositing.emission.strength');
    expect(targets('color', {})).toEqual([]);
  });

  it('binds Particle Emitter and Simulation Surface controls to matching inputs', () => {
    const material = emptyMaterialApplication('any');
    const targets = (type: 'boolean' | 'number', node: Partial<StageNodeData>) =>
      bindingTargets(
        { id: 'node', ...node },
        { type } as Parameters<typeof bindingTargets>[1],
        createAuthoringProject(),
      ).filter((path) => /^(particleEmitter|simulationSurface)\./u.test(path));
    const emitter = { particleEmitter: { processMaterial: material, drawMaterial: material } };
    expect(targets('boolean', emitter)).toEqual(['particleEmitter.emitting']);
    expect(targets('number', emitter)).toEqual([
      'particleEmitter.rateScale',
      'particleEmitter.speedScale',
    ]);
    expect(
      targets('number', {
        simulationSurface: { material, resolution: { width: 64, height: 64 } },
      }),
    ).toEqual(['simulationSurface.timeScale']);
    expect(targets('boolean', {})).toEqual([]);
  });

  it('binds the playing state and clip of an Audio Source to matching inputs', () => {
    const targets = (
      type: 'boolean' | 'number' | 'asset',
      playback: 'loop' | 'one-shot' = 'loop',
      allowedKinds?: string[],
    ) =>
      bindingTargets(
        {
          id: 'radio',
          audioSource: {
            asset: { $ref: { collection: 'assets', id: 'hum' } },
            playback,
          },
        },
        { type, allowedKinds } as Parameters<typeof bindingTargets>[1],
        createAuthoringProject(),
      ).filter((path) => path.startsWith('audioSource.'));
    expect(targets('boolean')).toEqual(['audioSource.playing']);
    expect(targets('boolean', 'one-shot')).toEqual([]);
    expect(targets('asset', 'one-shot', ['audio'])).toEqual(['audioSource.asset']);
    expect(targets('asset', 'loop', ['audio', 'image'])).toEqual([]);
    expect(targets('number')).toEqual(['audioSource.gain', 'audioSource.pitch']);
  });

  it('changes preview space and typed test inputs without editing authoring state', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [],
        inputs: {
          offset: { type: 'vec2', default: [1, 2] },
          enabled: { type: 'boolean', default: true },
          count: { type: 'integer', default: 3 },
        },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.change(screen.getByRole('combobox', { name: 'Preview space' }), {
      target: { value: 'world-3d' },
    });
    const offset = screen.getByRole('textbox', { name: 'offset X' });
    fireEvent.focus(offset);
    fireEvent.change(offset, { target: { value: '12' } });
    fireEvent.keyDown(offset, { key: 'Enter' });
    fireEvent.click(screen.getByRole('checkbox', { name: 'enabled' }));
    await waitFor(() =>
      expect(preview.inputs).toMatchObject({
        space: 'world-3d',
        testInputs: { offset: [12, 2], enabled: false },
      }),
    );
    // A drag previews live, and a right-click puts the chosen test value back.
    const handle = screen.getByText('count', { selector: '[data-scrub-handle]' });
    fireEvent.mouseDown(handle, { button: 0, buttons: 1, clientX: 0 });
    fireEvent.mouseMove(window, { buttons: 1, clientX: 8 });
    expect(preview.inputs).toMatchObject({ testInputs: { count: 5 } });
    fireEvent.mouseDown(window, { button: 2, buttons: 3 });
    expect(fireEvent.contextMenu(handle)).toBe(false);
    expect(preview.inputs).not.toHaveProperty('testInputs.count');
    fireEvent.click(screen.getByRole('button', { name: 'Reset offset' }));
    expect(preview.inputs).toMatchObject({ testInputs: { enabled: false } });
    expect(preview.inputs).not.toHaveProperty('testInputs.offset');
    expect(useProjectStore.getState().admittedProject?.compositions.panel).toEqual(
      project.compositions.panel,
    );
    expect(useProjectStore.getState().admittedProject?.stages).toEqual({});
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
  });

  it('creates authored nodes in its own save unit without editing a mounted Stage', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: { kind: 'composition', nodes: [] },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          { id: 'mounted', composition: { $ref: { collection: 'compositions', id: 'panel' } } },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Add Stage node' }));
    fireEvent.click(await screen.findByRole('menuitem', { name: 'Node' }));
    const nodes = () => useProjectStore.getState().admittedProject?.compositions.panel?.data.nodes;
    await waitFor(() => expect(nodes()).toEqual([{ id: 'node' }]));
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'node' })).toHaveAttribute('aria-pressed', 'true'),
    );
    fireEvent.keyDown(screen.getByRole('complementary', { name: 'Scene Tree' }), { key: 'F2' });
    const renameInput = screen.getByRole('textbox', { name: 'Rename node' });
    fireEvent.change(renameInput, { target: { value: 'root' } });
    fireEvent.keyDown(renameInput, { key: 'Enter' });
    await waitFor(() => expect(nodes()).toEqual([{ id: 'root' }]));
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'root' })).toHaveAttribute('aria-pressed', 'true'),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Add Stage node' }));
    fireEvent.click(await screen.findByRole('menuitem', { name: 'Node' }));
    await waitFor(() => expect(nodes()).toEqual([{ id: 'root', children: [{ id: 'node' }] }]));
    expect(useProjectStore.getState().admittedProject?.stages.hall).toEqual(project.stages.hall);
    expect(resolveSaveUnitForTab(tab, useProjectStore.getState().document)).toMatchObject({
      status: 'savable',
      descriptor: { id: 'record:compositions:panel' },
    });
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(nodes()).toEqual([{ id: 'root' }]);
  });

  it('does not leak Composition Root contract or test inputs when selecting a read-only nested Composition node', () => {
    const project = createAuthoringProject();
    project.compositions.child = {
      id: 'child',
      label: 'Child',
      data: { kind: 'composition', nodes: [{ id: 'inner' }] },
    };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          { id: 'mounted', composition: { $ref: { collection: 'compositions', id: 'child' } } },
        ],
        inputs: { enabled: { type: 'boolean', default: true } },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    expect(screen.getByText('Composition Contract')).toBeInTheDocument();
    expect(screen.getByText('Test inputs')).toBeInTheDocument();

    expect(screen.queryByRole('button', { name: 'inner (read-only)' })).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Expand mounted' }));
    fireEvent.click(screen.getByRole('button', { name: 'inner (read-only)' }));
    expect(screen.queryByText('Composition Contract')).not.toBeInTheDocument();
    expect(screen.queryByText('Node bindings')).not.toBeInTheDocument();
    expect(screen.queryByText('Test inputs')).not.toBeInTheDocument();
    expect(screen.getByText('Composition: child (read-only)')).toBeInTheDocument();
  });

  it('maps, edits and unbinds a transform from its own menu', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [{ id: 'cloth', transform: { position: [3, 4, 5] } }],
        inputs: {
          wind: { type: 'number', default: 5, min: 0, max: 10 },
          offset: { type: 'vec2', default: [7, 8] },
          open: { type: 'boolean', default: true },
        },
      },
    };
    admitNativeRendererCommandFixture(project);
    const user = userEvent.setup();
    render(<CompositionEditor tab={tab} />);
    const node = () =>
      useProjectStore.getState().admittedProject!.compositions.panel!.data.nodes[0]!;
    const x = () => screen.getByRole('textbox', { name: 'Position X' });
    const menu = () => screen.getByRole('button', { name: /^Position source: / });
    fireEvent.click(screen.getByRole('button', { name: 'cloth' }));

    // Keyboard only, up to the submenu of inputs that fit.
    menu().focus();
    await user.keyboard('{Enter}');
    expect(await screen.findByText('Set Value')).toBeInTheDocument();
    expect(screen.queryByRole('menuitem', { name: 'Bind Property' })).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('menuitem', { name: 'Bind Composition Input' }));
    const wind = await screen.findByText('wind', { selector: '[role=menuitem]' });
    expect(screen.getByRole('menuitem', { name: 'offset' })).toBeInTheDocument();
    expect(screen.queryByRole('menuitem', { name: 'open' })).not.toBeInTheDocument();
    fireEvent.click(wind);

    const form = await screen.findByRole('group', { name: 'Position mapping' });
    const end = within(form).getByRole('spinbutton', { name: 'Position to end 0' });
    fireEvent.change(end, { target: { value: '23' } });
    const from = within(form).getByRole('spinbutton', { name: 'Position from min' });
    fireEvent.change(from, { target: { value: '10' } });
    expect(within(form).getByRole('button', { name: 'Apply mapping' })).toBeDisabled();
    fireEvent.change(from, { target: { value: '0' } });
    fireEvent.click(within(form).getByRole('button', { name: 'Apply mapping' }));
    await waitFor(() =>
      expect(node().bindings?.['transform.position']).toEqual({
        input: 'wind',
        from: [0, 10],
        to: [
          [3, 4],
          [23, 4],
        ],
      }),
    );
    await waitFor(() => expect(form).not.toBeInTheDocument());
    expect(x()).toHaveValue('13');
    expect(x()).toHaveAttribute('readonly');
    expect(menu()).toHaveAccessibleName('Position source: Input wind, mapped');

    fireEvent.contextMenu(x());
    expect(await screen.findByText('Edit mapping')).toBeInTheDocument();
    fireEvent.click(screen.getByRole('menuitem', { name: 'Unbind' }));
    await waitFor(() => expect(node().bindings).toBeUndefined());
    expect(node().transform?.position).toEqual([13, 4, 5]);
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(node()).toMatchObject({
      transform: { position: [3, 4, 5] },
      bindings: { 'transform.position': { input: 'wind' } },
    });

    fireEvent.contextMenu(x());
    fireEvent.click(await screen.findByText('Go to input wind'));
    await waitFor(() => expect(screen.getByText('wind · number')).toHaveFocus());
  });

  it('binds an input of a nested mount in place of its value', async () => {
    const project = createAuthoringProject();
    const wind = { type: 'number' as const, default: 0, min: 0, max: 1 };
    project.compositions.lantern = {
      id: 'lantern',
      label: 'Lantern',
      data: { kind: 'composition', nodes: [], inputs: { sway: wind } },
    };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'lamp',
            composition: { $ref: { collection: 'compositions', id: 'lantern' } },
            inputs: { sway: 0.25 },
          },
        ],
        inputs: { wind: { ...wind, default: 0.75 } },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    const node = () =>
      useProjectStore.getState().admittedProject!.compositions.panel!.data.nodes[0]!;
    fireEvent.click(screen.getByRole('button', { name: 'lamp' }));
    const sway = () => screen.getByRole('textbox', { name: 'sway' });
    fireEvent.contextMenu(sway());
    fireEvent.click(await screen.findByText('Bind Composition Input'));
    fireEvent.click(await screen.findByText('wind', { selector: '[role=menuitem]' }));
    await waitFor(() => expect(node().bindings).toEqual({ 'inputs.sway': 'wind' }));
    expect(node().inputs).toBeUndefined();
    expect(sway()).toHaveValue('0.75');
    fireEvent.contextMenu(sway());
    fireEvent.click(await screen.findByText('Unbind'));
    await waitFor(() => expect(node().inputs).toEqual({ sway: 0.75 }));
    expect(node().bindings).toBeUndefined();
  });

  it('animates a bound field from the value that its input supplies, then adds a field to it', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [{ id: 'lamp', bindings: { 'transform.position': 'place' } }],
        inputs: { place: { type: 'vec2', default: [7, 8] } },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    const data = () => useProjectStore.getState().admittedProject!.compositions.panel!.data;
    fireEvent.click(screen.getByRole('button', { name: 'lamp' }));
    fireEvent.contextMenu(screen.getByLabelText('Position X'));
    fireEvent.click(await screen.findByText('Animate'));
    fireEvent.click(await screen.findByText('Keyframes'));
    await waitFor(() =>
      expect(data().motionTracks).toMatchObject([
        { id: 'lamp-position', root: { frames: [{ timeMs: 0, value: [7, 8, 0] }] } },
      ]),
    );
    fireEvent.contextMenu(screen.getByLabelText('Scale X'));
    fireEvent.click(await screen.findByText('Animate'));
    fireEvent.click(await screen.findByText('Add to lamp-position'));
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'lamp · scale keyframe 0 ms' })).toHaveAttribute(
        'aria-pressed',
        'true',
      ),
    );
    expect(data().nodes[0]!.motion).toHaveLength(1);
    expect(data().motionTracks).toHaveLength(1);
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
  });

  it('has a control for every target that a Composition Input can feed', () => {
    const project = createAuthoringProject();
    const asset = (id: string) => ({ $ref: { collection: 'assets' as const, id } });
    project.assets.hero = {
      id: 'hero',
      label: 'Hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/hero.glb' },
        aliases: [],
        imageMetadata: null,
        modelBindings: [{ kind: 'morph', bindingKey: 'smile', target: { name: 'Smile' } }],
      },
    };
    const kinds = {
      flag: { type: 'boolean', default: false },
      count: { type: 'integer', default: 1 },
      amount: { type: 'number', default: 1 },
      words: { type: 'string', default: '' },
      paint: { type: 'color', default: '#ffffff' },
      pair: { type: 'vec2', default: [1, 1] },
      triple: { type: 'vec3', default: [1, 1, 1] },
      image: { type: 'asset', allowedKinds: ['image'], default: asset('art') },
      sound: { type: 'asset', allowedKinds: ['audio'], default: asset('hum') },
      clip: { type: 'animation', default: { $ref: { collection: 'animations', id: 'a' } } },
      surface: { type: 'material', default: { $ref: { collection: 'materials', id: 'm' } } },
      move: { type: 'motion-track', default: { $ref: { collection: 'motion-tracks', id: 't' } } },
      style: {
        type: 'text-style',
        allowedStyles: ['s'],
        default: { kind: 'text-style', id: 's' },
      },
    } as unknown as NonNullable<CompositionData['inputs']>;
    project.compositions.child = {
      id: 'child',
      label: 'Child',
      data: { kind: 'composition', nodes: [], inputs: kinds },
    };
    const application = {
      ...emptyMaterialApplication('m'),
      parameters: Object.fromEntries(
        (
          [
            ['float', 1],
            ['int', 1],
            ['bool', true],
            ['vec2', [1, 1]],
            ['vec3', [1, 1, 1]],
            ['color', { r: 1, g: 1, b: 1, a: 1 }],
          ] as const
        ).map(([type, value]) => [`p.${type}`, { type, source: { kind: 'literal', value } }]),
      ),
      textures: { s_tex: { source: asset('art') } },
    } as unknown as NonNullable<StageNodeData['materialApplication']>;
    const deformations = new Set(
      stageParameterPaths('composition-input').flatMap((path) =>
        path.startsWith('deformation.') ? [path.split('.')[1]!] : [],
      ),
    );
    const nodes = [
      {
        id: 'picture',
        visual: { kind: 'image', image: asset('art') },
        materialApplication: application,
        compositing: { mask: { image: asset('art'), coverage: 'threshold' }, emission: {} },
        motion: [{ id: 'idle', track: { kind: 'inline', id: 'sway' } }],
      },
      {
        id: 'group',
        flatten: true,
        compositing: {},
        flattenMaterialApplication: application,
        composition: { $ref: { collection: 'compositions', id: 'child' } },
      },
      ...[...deformations].map((kind) => ({
        id: `bend-${kind.toLowerCase()}`,
        visualColor: '#ffffff',
        deformation: { kind, influence: { image: asset('art') }, r: {}, g: {}, b: {}, a: {} },
      })),
      {
        id: 'caption',
        text: {
          content: { source: { kind: 'inline', text: 'Hi' }, markup: 'plain' },
          bounds: { x: 0, y: 0, width: 10, height: 10 },
        },
      },
      { id: 'spot', light: { kind: 'spot' } },
      { id: 'sky', light: { kind: 'hemisphere' } },
      {
        id: 'block',
        mesh: { primitive: 'cube', size: [1, 1, 1], materialApplication: application },
      },
      { id: 'body', model: { asset: asset('hero'), morphWeights: { smile: 0.5 } } },
      { id: 'radio', audioSource: { asset: asset('hum'), playback: 'loop' } },
      {
        id: 'sparks',
        particleEmitter: { processMaterial: application, drawMaterial: application },
      },
      {
        id: 'pond',
        simulationSurface: { material: application, resolution: { width: 64, height: 64 } },
      },
    ] as unknown as StageNodeData[];
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: { kind: 'composition', nodes, inputs: kinds },
    };
    const targets = (node: StageNodeData) =>
      new Set(
        Object.values(kinds).flatMap((input) => [
          ...bindingTargets(node, input, project),
          ...responseMappingTargets(node, input, project).map(({ target }) => target),
        ]),
      );
    // The fixture itself must reach every parameter in the engine's contract.
    const reached = new Set(nodes.flatMap((node) => [...targets(node)]));
    expect(stageParameterPaths('composition-input').filter((path) => !reached.has(path))).toEqual(
      [],
    );

    admitNativeRendererCommandFixture(project);
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async () => ({ ok: false, diagnostics: [] })),
    });
    render(<CompositionEditor tab={tab} />);
    const missing: string[] = [];
    const spaceSelect = screen.getByRole('combobox', {
      name: 'Preview space',
    }) as HTMLSelectElement;
    for (const node of nodes) {
      const desiredSpace = node.light || node.model ? 'world-3d' : 'canvas-2d';
      if (spaceSelect.value !== desiredSpace)
        fireEvent.change(spaceSelect, { target: { value: desiredSpace } });
      fireEvent.click(screen.getByRole('button', { name: node.id }));
      for (const toggle of document.querySelectorAll(
        '[data-slot=inspector-section] > div > button[aria-expanded=false]',
      ))
        fireEvent.click(toggle);
      const shown = new Set(
        [...document.querySelectorAll<HTMLElement>('[data-parameter]')].map(
          (field) => field.dataset.parameter,
        ),
      );
      for (const target of targets(node))
        if (!shown.has(target)) missing.push(`${node.id} ${target}`);
    }
    expect(missing).toEqual([]);
  }, 20_000);

  it('lists the uses of an input, opens their fields, and reports a removal', async () => {
    const project = createAuthoringProject();
    project.compositions.child = {
      id: 'child',
      label: 'Child',
      data: {
        kind: 'composition',
        nodes: [],
        inputs: { shade: { type: 'material', default: '' } },
      },
    } as unknown as (typeof project.compositions)[string];
    project.materials.ink = {
      id: 'ink',
      label: 'Ink',
      data: { kind: 'material' },
    } as unknown as (typeof project.materials)[string];
    const ink = { $ref: { collection: 'materials' as const, id: 'ink' } };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        inputs: { look: { type: 'material', default: ink } },
        nodes: [
          {
            id: 'group',
            flatten: true,
            flattenMaterialApplication: emptyMaterialApplication('ink'),
            bindings: { 'flattenMaterialApplication.material': 'look' },
            children: [
              {
                id: 'lamp',
                composition: { $ref: { collection: 'compositions', id: 'child' } },
                bindings: { 'inputs.shade': 'look' },
              },
            ],
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<CompositionEditor tab={tab} />);
    const open = (name: string) => {
      fireEvent.click(
        within(screen.getByRole('list', { name: 'Used by: look' })).getByRole('button', { name }),
      );
    };
    fireEvent.click(screen.getByText('Composition Contract'));
    fireEvent.click(screen.getByText('look · material'));
    // This field is in a section that starts closed.
    open('group · flattenMaterialApplication.material');
    await waitFor(() =>
      expect(document.activeElement?.closest('[data-parameter]')).toHaveAttribute(
        'data-parameter',
        'flattenMaterialApplication.material',
      ),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Composition: Panel' }));
    fireEvent.click(screen.getByText('Composition Contract'));
    fireEvent.click(screen.getByText('look · material'));
    open('group/lamp · inputs.shade');
    await waitFor(() =>
      expect(document.activeElement?.closest('[data-parameter]')).toHaveAttribute(
        'data-parameter',
        'inputs.shade',
      ),
    );

    fireEvent.click(screen.getByRole('button', { name: 'Composition: Panel' }));
    fireEvent.click(screen.getByText('Composition Contract'));
    fireEvent.click(screen.getByText('look · material'));
    fireEvent.click(screen.getByRole('button', { name: 'Remove look' }));
    fireEvent.click(screen.getByRole('button', { name: 'Apply contract' }));
    expect(
      await screen.findByText(/Invalid binding 'group\/flattenMaterialApplication.material'/u),
    ).toBeInTheDocument();
    expect(
      useProjectStore.getState().admittedProject!.compositions.panel!.data.inputs,
    ).toHaveProperty('look');
  });
});
