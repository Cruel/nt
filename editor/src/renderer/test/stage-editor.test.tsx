import { emptyMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import { HotkeysProvider } from '@tanstack/react-hotkeys';
import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { useEffect } from 'react';
import type { StageData } from '../../shared/project-schema/authoring-spatial';
import { rewriteSameRecordReferences } from '../editors/stages/stage-tree-refactoring';
import { StageEditor } from '@/editors/stages/StageEditor';
import { usePreferencesStore } from '@/stores/preferences-store';
import { EDITOR_HOTKEYS } from '../../shared/editor-hotkeys';
import { commitSpatialNodeField } from '@/editors/stages/spatial-record-editing';
import { HotspotFocusWorkspace } from '@/components/hotspots/HotspotFocusWorkspace';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { flushSpeculativeGestures } from '@/commands/speculative-gesture';
import { dispatchStageViewportEvent } from '@/preview/stage-viewport-events';
import { applyJsonPatch } from '@/project/json-patch';
import { getJsonAtPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  defaultVariableData,
  type VariableData,
} from '../../shared/project-schema/authoring-variables';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { WorkbenchEditorLocationProvider } from '@/workbench/workbench-editor-location';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { usePendingInputStore } from '@/workbench/pending-input-store';
import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';
import type {
  StageViewportEditConfig,
  ViewportTransform,
  ViewportGestureIntent,
} from '../../shared/preview-protocol';
import type {
  AppliedPreviewDocumentResult,
  StageTransientClear,
  StageTransientPatch,
} from '../../shared/focused-preview-contracts';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { StageOverlayRetirement } from '@/preview/focused-preview-coordinator';

const host = vi.hoisted(() => ({
  configure: vi
    .fn<(config: StageViewportEditConfig | null, resumePendingInput?: boolean) => Promise<void>>()
    .mockResolvedValue(undefined),
  camera: vi.fn<(placement: unknown) => Promise<void>>().mockResolvedValue(undefined),
  revealed: undefined as boolean | undefined,
  finish: vi.fn().mockResolvedValue(undefined),
  clear: vi.fn().mockResolvedValue(undefined),
  inspection: vi.fn().mockResolvedValue(null),
  controller: vi.fn().mockResolvedValue(undefined),
  audioAudition: vi.fn().mockResolvedValue(undefined),
  sample: vi.fn().mockResolvedValue(undefined),
  transientPatch: vi
    .fn<(patch: StageTransientPatch) => Promise<void>>()
    .mockResolvedValue(undefined),
  transientCommitted: vi.fn().mockResolvedValue(undefined),
  transientClear: vi
    .fn<(clear: StageTransientClear) => Promise<void>>()
    .mockResolvedValue(undefined),
  inputs: null as unknown,
  deferApply: false,
  publish: null as ((pictureRevision?: string) => void) | null,
  fail: null as ((message: string) => void) | null,
  prepareRetirement: null as ((revision: number) => StageOverlayRetirement | undefined) | null,
}));

const materialResource = vi.hoisted(() => ({ value: null as unknown }));
vi.mock('@/material-preview/material-preview-provider', async (importOriginal) => ({
  ...(await importOriginal<object>()),
  useMaterialPreviewResource: () => materialResource.value,
}));

vi.mock('@/preview/DerivedPreviewPane', () => {
  let committed: AppliedPreviewDocumentResult | null = null;
  const lease = {
    leaseId: 'stage-lease',
    committedFocusedResult: () => committed,
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        setStageViewportEdit: host.configure,
        setStageCameraPreview: host.camera,
        setStageViewportInspection: host.inspection,
        finishStageViewportDrag: host.finish,
        clearStageViewportOverlays: host.clear,
        setFocusedPreviewSampleTime: host.sample,
        setFocusedControllerMode: host.controller,
        setFocusedAudioAudition: host.audioAudition,
        applyStageTransientPatch: host.transientPatch,
        clearStageTransientPatch: host.transientClear,
        markStageTransientCommitted: host.transientCommitted,
        isFocusedControllerActive: (generation: number) =>
          committed?.sampleGeneration === generation &&
          host.controller.mock.calls.at(-1)?.[2] === 'play',
        subscribeFocusedControllerState: () => () => undefined,
      }),
  } as unknown as PreviewHostLease;
  return {
    DerivedPreviewPane: ({
      root,
      inputs,
      onLease,
      onFocusedDocumentApplied,
      onFocusedDocumentFailure,
      prepareOverlayRetirement,
      revealFocusedDocument,
    }: {
      revealFocusedDocument?: boolean;
      root?: { recordId: string };
      inputs?: unknown;
      onLease?: (lease: PreviewHostLease) => void;
      onFocusedDocumentApplied?: (result: AppliedPreviewDocumentResult) => void;
      onFocusedDocumentFailure?: (message: string) => void;
      prepareOverlayRetirement?: (revision: number) => StageOverlayRetirement | undefined;
    }) => {
      host.inputs = inputs;
      host.revealed = revealFocusedDocument;
      const project = useProjectStore((state) => state.projectInstanceId);
      const revision = useProjectStore((state) => state.projectRevision);
      useEffect(() => {
        onLease?.(lease);
      }, [onLease]);
      useEffect(() => {
        const nativeRevision = useCommandStore.getState().nativeWorkingRevision;
        const retirement =
          nativeRevision === null ? undefined : prepareOverlayRetirement?.(nativeRevision);
        const publish = (pictureRevision?: string) => {
          retirement?.acknowledge();
          committed = {
            disposition: 'applied',
            kind: 'stage-preview',
            recordId: root?.recordId ?? 'hall',
            projectInstanceId: project!,
            revision: pictureRevision ?? `sha256:${revision.toString(16).padStart(64, '0')}`,
            resourceStageGeneration: revision,
            sampleGeneration: revision + 1,
          };
          onFocusedDocumentApplied?.(committed);
        };
        host.publish = publish;
        host.fail = onFocusedDocumentFailure ?? null;
        host.prepareRetirement = prepareOverlayRetirement ?? null;
        if (!host.deferApply) publish();
      }, [
        onFocusedDocumentApplied,
        onFocusedDocumentFailure,
        prepareOverlayRetirement,
        project,
        revision,
        root?.recordId,
      ]);
      return <div>Native preview</div>;
    },
  };
});

const session = '5b33af83-d804-444c-b0dc-e8f10e4d03a0';
const pointer = '/stages/hall/data/nodes/0/transform/position';
const tab = {
  id: 'tab:stage-detail:stages:hall',
  title: 'Hall',
  editorType: 'stage-detail',
  resource: {
    kind: 'record' as const,
    stableId: 'record:stages:hall',
    collection: 'stages',
    entityId: 'hall',
  },
};

describe('Stage editor viewport command boundary', () => {
  it('restores a saved collapsed Timeline on mount even with existing tracks', () => {
    const key = 'react-resizable-panels:stage-editor-timeline-v1';
    const previous = localStorage.getItem(key);
    localStorage.setItem(key, JSON.stringify({ canvas: 100, timeline: 0 }));
    try {
      const project = createAuthoringProject();
      project.stages.hall = {
        id: 'hall',
        label: 'Hall',
        data: {
          kind: 'stage',
          space: 'canvas-2d',
          nodes: [],
          motionTracks: [
            {
              id: 'drift',
              durationMs: 100,
              root: {
                type: 'keyframes',
                durationMs: 100,
                target: 'self',
                property: 'position',
                frames: [{ timeMs: 0, value: [0, 0, 0] }],
              },
            },
          ],
        },
      };
      admitNativeRendererCommandFixture(project);
      const view = render(<StageEditor tab={tab} />);
      expect(screen.getByRole('button', { name: 'Timeline (1)' })).toHaveAttribute(
        'aria-expanded',
        'false',
      );
      view.unmount();
    } finally {
      if (previous === null) localStorage.removeItem(key);
      else localStorage.setItem(key, previous);
    }
  });
  it('defaults a 0-track Stage Timeline to collapsed without overwriting saved expanded height', () => {
    const key = 'react-resizable-panels:stage-editor-timeline-v1';
    const previous = localStorage.getItem(key);
    localStorage.setItem(key, JSON.stringify({ canvas: 65, timeline: 35 }));
    try {
      const project = createAuthoringProject();
      project.stages.hall = {
        id: 'hall',
        label: 'Hall',
        data: { kind: 'stage', space: 'canvas-2d', nodes: [{ id: 'sprite' }] },
      };
      admitNativeRendererCommandFixture(project);
      const view = render(<StageEditor tab={tab} />);
      expect(screen.getByRole('button', { name: 'Timeline (0)' })).toHaveAttribute(
        'aria-expanded',
        'false',
      );
      expect(JSON.parse(localStorage.getItem(key) ?? '{}')).toEqual({ canvas: 65, timeline: 35 });

      view.unmount();
    } finally {
      if (previous === null) localStorage.removeItem(key);
      else localStorage.setItem(key, previous);
    }
  });
  it('derives StageViewportToolbar tooltips and shortcut help dynamically from effective viewport bindings and omits unbound badges', async () => {
    usePreferencesStore.getState().resetToDefaults();
    try {
      const project = createAuthoringProject();
      project.stages.hall = {
        id: 'hall',
        label: 'Hall',
        data: { kind: 'stage', space: 'canvas-2d', nodes: [{ id: 'sprite' }] },
      };
      admitNativeRendererCommandFixture(project);
      const view = render(
        <HotkeysProvider appHotkeys={EDITOR_HOTKEYS} defaultOptions={{ platform: 'linux' }}>
          <StageEditor tab={tab} />
        </HotkeysProvider>,
      );

      expect(screen.getByRole('button', { name: 'select' })).toHaveAttribute('title', 'Select (Q)');
      expect(screen.getByRole('button', { name: 'move' })).toHaveAttribute('title', 'Move (W)');
      expect(screen.getByRole('button', { name: 'rotate' })).toHaveAttribute('title', 'Rotate (E)');
      expect(screen.getByRole('button', { name: 'Pivot Edit' })).toHaveAttribute(
        'title',
        'Pivot Edit (V)',
      );
      expect(screen.getByRole('button', { name: 'Frame' })).toHaveAttribute(
        'title',
        'Frame selection (F)',
      );

      fireEvent.click(screen.getByRole('button', { name: 'Viewport shortcuts' }));
      expect(await screen.findByText('Q / W / E / R')).toBeInTheDocument();

      act(() => {
        usePreferencesStore.getState().setHotkeyOverride('viewport.move', 'G');
        usePreferencesStore.getState().setHotkeyOverride('viewport.rotate', null);
        usePreferencesStore.getState().setHotkeyOverride('viewport.pivot', null);
        usePreferencesStore.getState().setHotkeyOverride('viewport.frame', 'Mod+F');
      });

      expect(screen.getByRole('button', { name: 'move' })).toHaveAttribute('title', 'Move (G)');
      expect(screen.getByRole('button', { name: 'rotate' })).toHaveAttribute('title', 'Rotate');
      expect(screen.getByRole('button', { name: 'Pivot Edit' })).toHaveAttribute(
        'title',
        'Pivot Edit',
      );
      expect(screen.getByRole('button', { name: 'Frame' })).toHaveAttribute(
        'title',
        'Frame selection (Ctrl+F)',
      );

      expect(await screen.findByText('Q / G / R')).toBeInTheDocument();
      expect(screen.getByText('Ctrl+F')).toBeInTheDocument();
      expect(screen.queryByText('Pivot Edit', { selector: 'dd' })).not.toBeInTheDocument();

      view.unmount();
    } finally {
      usePreferencesStore.getState().resetToDefaults();
    }
  });
  it('toggles StageViewportToolbar inspection modes and overlays without mutating Project data or Undo history', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: { kind: 'stage', space: 'canvas-2d', nodes: [{ id: 'sprite' }] },
    };
    admitNativeRendererCommandFixture(project);
    const beforeProject = JSON.stringify(useProjectStore.getState().admittedProject);
    const beforeRevision = useCommandStore.getState().nativeWorkingRevision;

    const view = render(
      <HotkeysProvider appHotkeys={EDITOR_HOTKEYS} defaultOptions={{ platform: 'linux' }}>
        <StageEditor tab={tab} />
      </HotkeysProvider>,
    );

    const inspectButton = screen.getByRole('button', { name: 'Viewport inspection' });
    expect(inspectButton).toHaveAttribute('aria-pressed', 'false');
    fireEvent.click(inspectButton);

    expect(await screen.findByText('Viewport Inspection')).toBeInTheDocument();
    fireEvent.click(screen.getByRole('radio', { name: 'Visual Mask coverage' }));
    expect(screen.getByRole('radio', { name: 'Visual Mask coverage' })).toHaveAttribute(
      'aria-checked',
      'true',
    );
    expect(inspectButton).toHaveAttribute('aria-pressed', 'true');

    fireEvent.click(screen.getByRole('radio', { name: 'Deformation weights' }));
    expect(
      screen.getByRole('radiogroup', { name: 'Deformation weight channel' }),
    ).toBeInTheDocument();
    fireEvent.click(screen.getByRole('radio', { name: 'G' }));

    fireEvent.click(screen.getByLabelText('Neutral grid wireframe'));
    fireEvent.click(screen.getByLabelText('Displaced grid wireframe'));
    fireEvent.click(screen.getByLabelText('Conservative bounds'));
    fireEvent.click(screen.getByLabelText('Render Surface previews'));

    // Inspection toggles never mutate Project data or Undo history.
    expect(JSON.stringify(useProjectStore.getState().admittedProject)).toBe(beforeProject);
    expect(useCommandStore.getState().nativeWorkingRevision).toBe(beforeRevision);

    fireEvent.click(screen.getByRole('button', { name: 'Reset' }));
    expect(inspectButton).toHaveAttribute('aria-pressed', 'false');

    view.unmount();
  });
  it('shows a space summary and hint when selecting Root on an inline canvas-2d Room Stage', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: {
        ...defaultRoomData('Foyer'),
        stages: [{ inline: { id: 'hall', space: 'canvas-2d', nodes: [], toneMapping: 'none' } }],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} inlineStageId="room:foyer:hall" />);
    expect(screen.getByText('Canvas 2D')).toBeInTheDocument();
    expect(
      screen.getByText('Select a node in the Scene Tree to inspect its properties.'),
    ).toBeInTheDocument();
    expect(screen.getByLabelText('Tone mapping')).toHaveValue('none');
    fireEvent.click(screen.getByRole('button', { name: 'Reset tone mapping' }));
    const read = () => useProjectStore.getState().admittedProject!.rooms.foyer!.data.stages[0]!;
    await waitFor(() => {
      const mount = read();
      expect('inline' in mount && mount.inline.toneMapping).toBeUndefined();
    });
  });
  it('enables tone mapping curves on a Canvas2D Stage when an output uses HDR', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [{ id: 'cam', camera: { projection: 'canvas-2d' } }],
        outputs: [
          {
            camera: { compositionInstances: [], terminal: ['cam'] },
            colorPipeline: 'hdr',
            target: { kind: 'viewport' },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    const curve = screen.getByLabelText('Tone mapping');
    expect(curve).not.toBeDisabled();
    expect(curve).toHaveValue('none');
    fireEvent.change(curve, { target: { value: 'reinhard' } });
    await waitFor(() => {
      expect(useProjectStore.getState().admittedProject!.stages.hall!.data.toneMapping).toBe(
        'reinhard',
      );
    });
  });
  it('authors World3D tone mapping and kind-specific Light fields in native history', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: { kind: 'stage', space: 'world-3d', nodes: [{ id: 'sprite' }, { id: 'other' }] },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    const read = () => useProjectStore.getState().admittedProject!.stages.hall!.data;
    const curve = screen.getByLabelText('Tone mapping');
    expect(curve).toHaveValue('aces');
    fireEvent.change(curve, { target: { value: 'reinhard' } });
    await waitFor(() => expect(read().toneMapping).toBe('reinhard'));
    fireEvent.click(screen.getByRole('button', { name: 'Reset tone mapping' }));
    await waitFor(() => expect(read().toneMapping).toBeUndefined());
    expect(curve).toHaveValue('aces');
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    expect(screen.queryByLabelText('Tone mapping')).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Stage: Hall' }));
    expect(screen.getByLabelText('Tone mapping')).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    expect(screen.queryByLabelText('Light kind')).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(screen.getByRole('button', { name: 'Light' }));
    await waitFor(() => expect(read().nodes[0]?.light?.kind).toBe('point'));
    fireEvent.change(screen.getByLabelText('Light kind'), { target: { value: 'spot' } });
    await waitFor(() => expect(read().nodes[0]?.light?.kind).toBe('spot'));
    fireEvent.change(screen.getByLabelText('Intensity'), { target: { value: '2.5' } });
    fireEvent.blur(screen.getByLabelText('Intensity'));
    await waitFor(() => expect(read().nodes[0]?.light?.intensity).toBe(2.5));
    fireEvent.change(screen.getByLabelText('Light kind'), { target: { value: 'hemisphere' } });
    await waitFor(() => expect(read().nodes[0]?.light?.kind).toBe('hemisphere'));
    expect(screen.queryByLabelText('Range')).not.toBeInTheDocument();
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read().nodes[0]?.light?.kind).toBe('spot');
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read().nodes[0]?.light?.kind).toBe('hemisphere');
    expect(read().nodes[1]).toEqual({ id: 'other' });
  });
  it('chooses a Stage Audio Listener and keeps it through a rename', async () => {
    const project = createAuthoringProject();
    const data: StageData = {
      kind: 'stage',
      space: 'canvas-2d',
      nodes: [{ id: 'room', children: [{ id: 'ear' }] }],
    };
    project.stages.hall = { id: 'hall', label: 'Hall', data };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    const read = () => useProjectStore.getState().admittedProject!.stages.hall!.data.audioListener;
    const picker = () => screen.getByLabelText('Audio Listener');
    fireEvent.change(picker(), { target: { value: 'room/ear' } });
    const chosen = { compositionInstances: [], terminal: ['room', 'ear'] };
    await waitFor(() => expect(read()).toEqual(chosen));
    expect(
      rewriteSameRecordReferences(
        { ...data, audioListener: chosen },
        [{ id: 'hall', children: [{ id: 'ear' }] }],
        ['room'],
        ['hall'],
      ).audioListener,
    ).toEqual({ compositionInstances: [], terminal: ['hall', 'ear'] });
    fireEvent.change(picker(), { target: { value: '' } });
    await waitFor(() => expect(read()).toBeUndefined());
  });
  it('authors and clears a World3D Stage spring wind through native history', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: { kind: 'stage', space: 'world-3d', nodes: [] },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    const read = () => useProjectStore.getState().admittedProject!.stages.hall!.data.springWind;
    fireEvent.change(screen.getByLabelText('SpringBone world wind X'), { target: { value: '2' } });
    await waitFor(() => expect(read()).toEqual([2, 0, 0]));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()).toBeUndefined();
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()).toEqual([2, 0, 0]);
    fireEvent.change(screen.getByLabelText('SpringBone world wind X'), { target: { value: '0' } });
    await waitFor(() => expect(read()).toBeUndefined());
  });
  it('switches a Node sampler between an image and local or exported simulation state', async () => {
    const project = createAuthoringProject();
    project.materials.water = {
      id: 'water',
      label: 'Water',
      data: defaultMaterialData('Water', 'simulation-shallow-water'),
    };
    project.materials.paint = {
      id: 'paint',
      label: 'Paint',
      data: defaultMaterialData('Paint', 'engine-2d'),
    };
    const surface = {
      material: emptyMaterialApplication('water'),
      resolution: { width: 64, height: 64 },
      attachmentCount: 2,
    };
    project.assets.logo = {
      id: 'logo',
      label: 'Logo',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/logo.png' },
        aliases: [],
        extension: '.png',
        imageMetadata: { width: 10, height: 10, hasAlpha: true, orientation: 1 },
      },
    };
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [{ id: 'private', simulationSurface: surface }],
        surfaces: { public: { node: 'private' } },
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
            id: 'paint',
            visualColor: '#ffffff',
            materialApplication: emptyMaterialApplication('paint'),
          },
          { id: 'pond', simulationSurface: surface },
          { id: 'mount', composition: { $ref: { collection: 'compositions', id: 'panel' } } },
        ],
      },
    };
    materialResource.value = {
      resolved: { parameters: {} },
      derivedInterface: {
        uniforms: {},
        samplers: { s_field: { type: 'texture2d', stage: 6, binding: null } },
      },
    };
    try {
      admitNativeRendererCommandFixture(project);
      render(<StageEditor tab={tab} />);
      fireEvent.click(screen.getByRole('button', { name: 'paint' }));
      fireEvent.click(await screen.findByRole('button', { name: 'Override' }));
      const texture = () =>
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[0]?.materialApplication
          ?.textures.s_field;
      await waitFor(() =>
        expect(texture()).toEqual({ source: { $ref: { collection: 'assets', id: 'logo' } } }),
      );
      const choose = async (label: string, option: string) => {
        screen.getByRole('combobox', { name: label }).focus();
        await userEvent.keyboard('{ArrowDown}');
        await userEvent.click(await screen.findByRole('option', { name: option }));
      };
      await choose('Texture source for s_field', 'pond');
      await waitFor(() => expect(texture()).toEqual({ simulationSurface: { node: 'pond' } }));
      await choose('Texture source for s_field', 'mount · public');
      await waitFor(() =>
        expect(texture()).toEqual({ simulationSurface: { node: 'mount', export: 'public' } }),
      );
      await choose('State attachment for s_field', 'Attachment 1');
      await choose('Texture filter for s_field', 'Linear');
      await waitFor(() =>
        expect(texture()).toEqual({
          simulationSurface: { node: 'mount', export: 'public', attachment: 1 },
          filter: 'linear',
        }),
      );
    } finally {
      materialResource.value = null;
    }
  });

  beforeEach(() => {
    host.configure.mockClear();
    host.finish.mockClear();
    host.clear.mockClear();
    host.sample.mockClear();
    host.controller.mockClear();
    host.audioAudition.mockClear();
    host.transientPatch.mockClear();
    host.transientClear.mockClear();
    host.transientCommitted.mockClear();
    host.deferApply = false;
    host.publish = null;
    host.fail = null;
    host.prepareRetirement = null;
    const project = createAuthoringProject({ id: 'native-command', name: 'Stage fixture' });
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [{ id: 'leaf' }],
        inputs: { offset: { type: 'vec2', default: [1, 2] } },
      },
    };
    project.assets.logo = {
      id: 'logo',
      label: 'Logo',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/logo.png' },
        aliases: [],
        extension: '.png',
        contentHash: 'sha256:' + 'b'.repeat(64),
        imageMetadata: { width: 400, height: 200, hasAlpha: true, orientation: 1 },
      },
    };
    project.animations.pulse = {
      id: 'pulse',
      label: 'Pulse',
      data: {
        kind: 'animation',
        canvas: { width: 16, height: 32 },
        defaultMotionId: 'idle',
        motions: [
          {
            id: 'idle',
            kind: 'sprite-sequence',
            markers: [],
            frames: [{ image: { $ref: { collection: 'assets', id: 'logo' } }, durationMs: 100 }],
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
            id: 'sprite',
            transform: { position: [0, 0, 0] },
            bounds: { x: 0, y: 0, width: 10, height: 10 },
          },
          { id: 'other', transform: { position: [1, 2, 0] } },
        ],
      },
    };
    let nativeDocument = toJsonValue(project);
    useProjectStore.getState().clearProject();
    expect(
      useProjectStore.getState().loadProjectDocument({
        document: nativeDocument,
        savedDocument: nativeDocument,
        projectPath: '/fixture/native-command',
        projectFilePath: '/fixture/native-command/project.yaml',
        projectSessionId: session,
        scriptSourcePaths: {},
      }),
    ).toBe(true);
    useCommandStore.getState().resetCommandHistory();
    useCommandStore.getState().enableNativeCommandMode(0);
    Object.defineProperty(window.noveltea, 'nativeProjectPatch', {
      configurable: true,
      writable: true,
      value: vi.fn(async (_session, revision, patches) => {
        nativeDocument = applyJsonPatch(nativeDocument, patches).document;
        const record = getJsonAtPointer(nativeDocument, '/stages/hall');
        const snapshot = {
          workingRevision: revision + 1,
          diskSourceRevision: 'sha256:' + '0'.repeat(64),
          source: record,
          normalized: record,
          dirtyPatches: [],
          dirty: true,
          valid: true,
          diagnostics: [],
        };
        return {
          accepted: true,
          error: '',
          baseWorkingRevision: revision,
          workingRevision: revision + 1,
          affectedRecords: ['stages/hall'],
          affectedSnapshots: { 'stages/hall': snapshot },
          dirtyOwnerUpdates: {
            'stages/hall': {
              dirty: true,
              deleted: false,
              diskSourceRevision: snapshot.diskSourceRevision,
              conflictingPaths: [],
            },
          },
          projectDirty: true,
          projectValid: true,
          diagnosticsGeneration: 0,
          projectDiagnostics: [],
          graphProof: { graphGeneration: null, graphComplete: false, incompleteOwners: [] },
          diagnosticsAdded: [],
          diagnosticsRemoved: [],
        };
      }),
    });
  });

  afterEach(() => {
    materialResource.value = null;
    cleanup();
    usePendingInputStore.getState().resetPendingInputs();
    Reflect.deleteProperty(window.noveltea, 'nativeProjectPatch');
    useProjectStore.getState().clearProject();
    useCommandStore.getState().resetCommandHistory();
  });

  async function editConfiguration() {
    await waitFor(() =>
      expect(host.configure.mock.calls.at(-1)?.[0]?.nodePath).toEqual(['sprite']),
    );
    return host.configure.mock.calls.at(-1)![0]!;
  }

  function emit(
    config: StageViewportEditConfig,
    dragId: string,
    event:
      | { phase: 'begin'; nodePath?: string[] }
      | { phase: 'begin'; nodePaths: string[][]; intentKind: 'group' }
      | { phase: 'begin'; nodePath: string[]; intentKind: 'bounds' | 'attachment' | 'model-node' }
      | { phase: 'cancel' }
      | { phase: 'update' | 'release'; position: [number, number, number] }
      | { phase: 'update' | 'release'; transform: ViewportTransform }
      | { phase: 'update' | 'release'; intent: ViewportGestureIntent },
  ) {
    dispatchStageViewportEvent(config.routeId, {
      version: 1,
      type: 'stage-viewport-drag',
      configurationId: config.configurationId,
      routeId: config.routeId,
      dragId,
      ...event,
    });
  }

  it('shows a visibility toggle at once and restores the picture when the edit is rejected', async () => {
    render(<StageEditor tab={tab} />);
    await waitFor(() => expect(host.configure).toHaveBeenCalled());
    const commit = window.noveltea.nativeProjectPatch as ReturnType<typeof vi.fn>;
    let reject = (_error: Error) => {};
    commit.mockImplementationOnce(() => new Promise((_resolve, fail) => (reject = fail)));

    fireEvent.click(screen.getByRole('button', { name: 'Hide other' }));
    // The picture changes while the edit is still being saved.
    await waitFor(() => expect(host.transientPatch).toHaveBeenCalledTimes(1));
    expect(host.transientPatch.mock.lastCall?.[0]).toMatchObject({
      recordId: 'hall',
      nodePath: ['other'],
      ops: [{ op: 'add', path: '/visible', value: false }],
    });
    await waitFor(() => expect(host.transientCommitted).toHaveBeenCalledTimes(1));
    expect(host.transientClear).not.toHaveBeenCalled();

    await waitFor(() => expect(commit).toHaveBeenCalled());
    await act(async () => reject(new Error('rejected')));
    await waitFor(() => expect(host.transientClear).toHaveBeenCalledTimes(1));
    expect(host.transientClear.mock.lastCall![0].requestSeq).toBeGreaterThan(
      host.transientPatch.mock.lastCall![0].requestSeq,
    );
  });

  it('stops an audition when a visible Stage loses workbench focus', async () => {
    const project = structuredClone(useProjectStore.getState().admittedProject!);
    project.assets.tone = {
      id: 'tone',
      label: 'Tone',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/tone.wav' },
        aliases: [],
        extension: '.wav',
        imageMetadata: null,
        contentHash: 'sha256:' + 'e'.repeat(64),
      },
    };
    project.stages.hall!.data.nodes[0]!.audioSource = {
      asset: { $ref: { collection: 'assets', id: 'tone' } },
      playback: 'loop',
    };
    admitNativeRendererCommandFixture(project);
    const groupId = useWorkbenchStore.getState().activeGroupId;
    render(
      <WorkbenchEditorLocationProvider
        location={{ tabId: tab.id, groupId, isVisible: true, isActiveInGroup: true }}
      >
        <StageEditor tab={tab} />
      </WorkbenchEditorLocationProvider>,
    );
    const audition = screen.getByRole('button', { name: 'Audition Audio' });
    await waitFor(() => expect(audition).toBeEnabled());
    fireEvent.change(screen.getByLabelText('Audition Camera'), { target: { value: 'workspace' } });
    fireEvent.click(audition);
    await waitFor(() =>
      expect(host.audioAudition).toHaveBeenLastCalledWith(
        expect.any(Number),
        'play',
        'workspace',
        undefined,
      ),
    );
    const firstGeneration = host.audioAudition.mock.lastCall![0];
    try {
      act(() => useWorkbenchStore.setState({ activeGroupId: 'another-group' }));
      await waitFor(() => expect(audition).toBeDisabled());
      expect(host.audioAudition).toHaveBeenLastCalledWith(firstGeneration, 'stop', 'authored');
      expect(useProjectStore.getState().admittedProject).toEqual(project);
    } finally {
      act(() => useWorkbenchStore.setState({ activeGroupId: groupId }));
    }
  });

  it('authors speech-reactive transform drivers through native history', async () => {
    const project = structuredClone(useProjectStore.getState().admittedProject!);
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(screen.getByRole('button', { name: 'Reactive Drivers' }));
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'Add speech reactive' })).toBeInTheDocument(),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Add speech reactive' }));
    const read = () =>
      useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!.reactiveDrivers;
    await waitFor(() =>
      expect(read()?.at(-1)).toEqual({
        type: 'speech-reactive',
        property: 'position',
        amplitude: [0, 0, 0],
      }),
    );
    const amplitude = screen.getByLabelText('Y amplitude');
    fireEvent.change(amplitude, { target: { value: '2.5' } });
    fireEvent.blur(amplitude);
    await waitFor(() => expect(read()?.at(-1)).toMatchObject({ amplitude: [0, 2.5, 0] }));
    const threshold = screen.getByLabelText('Threshold');
    fireEvent.change(threshold, { target: { value: '1' } });
    fireEvent.blur(threshold);
    expect(threshold).toHaveAttribute('aria-invalid', 'true');
    expect(read()?.at(-1)).not.toHaveProperty('threshold');
    fireEvent.change(threshold, { target: { value: '0.25' } });
    fireEvent.blur(threshold);
    await waitFor(() => expect(read()?.at(-1)).toMatchObject({ threshold: 0.25 }));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()?.at(-1)).not.toHaveProperty('threshold');
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()?.at(-1)).toMatchObject({ threshold: 0.25 });
  });

  it('authors a Controller and single Stage Activity contract through native commands', async () => {
    const project = structuredClone(useProjectStore.getState().admittedProject!);
    project.scripts = {};
    project.bootstrapModule = { $ref: { collection: 'scripts', id: 'controller' } };
    project.scripts.controller = {
      id: 'controller',
      label: 'Controller script',
      data: {
        kind: 'script-module',
        source: { kind: 'project-file', path: 'scripts/bootstrap.lua' },
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(screen.getByRole('button', { name: 'Controller' }));
    fireEvent.click(await screen.findByRole('button', { name: /Controller script/i }));
    const read = () =>
      useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!.controller;
    await waitFor(() => expect(read()?.script.$ref.id).toBe('controller'));
    const fixedStep = screen.getByLabelText(/fixed step/i);
    fireEvent.change(fixedStep, { target: { value: '1.' } });
    fireEvent.blur(fixedStep);
    expect(fixedStep).toHaveValue('1.');
    expect(fixedStep).toHaveAttribute('aria-invalid', 'true');
    expect(read()?.fixedStepMs).toBeUndefined();
    expect(
      Object.values(usePendingInputStore.getState().entriesBySaveUnitId).flatMap(Object.values),
    ).toEqual(expect.arrayContaining([expect.objectContaining({ value: '1.' })]));
    fireEvent.change(fixedStep, { target: { value: '16' } });
    fireEvent.blur(fixedStep);
    await waitFor(() => expect(read()?.fixedStepMs).toBe(16));
    await waitFor(() => expect(usePendingInputStore.getState().entriesBySaveUnitId).toEqual({}));

    fireEvent.click(screen.getByRole('switch', { name: 'Activity contract' }));
    await waitFor(() => expect(read()?.activityContract?.outcomes).toEqual({ complete: {} }));
    fireEvent.click(screen.getByRole('switch', { name: 'Allow cancel' }));
    await waitFor(() => expect(read()?.activityContract?.allowCancel).toBe(true));
    fireEvent.change(screen.getByLabelText('New input name'), { target: { value: 'enabled' } });
    fireEvent.click(screen.getByRole('button', { name: 'Add input' }));
    await waitFor(() =>
      expect(read()?.activityContract?.inputs).toEqual({ enabled: { type: 'boolean' } }),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(read()?.activityContract?.inputs).toBeUndefined();
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(read()?.activityContract?.inputs).toEqual({ enabled: { type: 'boolean' } });
    fireEvent.click(screen.getByRole('button', { name: 'Remove Controller' }));
    await waitFor(() => expect(read()).toBeUndefined());
  });

  it('links to the Rooms mounting the Stage', () => {
    const project = structuredClone(useProjectStore.getState().admittedProject!);
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: {
        ...defaultRoomData('Foyer'),
        stages: [{ slotId: 'main', stage: { $ref: { collection: 'stages', id: 'hall' } } }],
      },
    };
    useWorkbenchStore.getState().resetWorkbench();
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Foyer' }));
    expect(Object.values(useWorkbenchStore.getState().tabsById)).toContainEqual(
      expect.objectContaining({
        editorType: 'room-detail',
        resource: expect.objectContaining({ entityId: 'foyer' }),
      }),
    );
    useWorkbenchStore.getState().resetWorkbench();
  });

  it('commits qualified inline viewport gestures to the Room and undoes them without touching a standalone Stage', async () => {
    const project = structuredClone(useProjectStore.getState().admittedProject!);
    const original = structuredClone(project.stages.hall!.data);
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: {
        ...defaultRoomData('Foyer'),
        stages: [
          { slotId: 'shared', stage: { $ref: { collection: 'stages', id: 'hall' } } },
          { inline: { id: 'hall', space: original.space, nodes: structuredClone(original.nodes) } },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(
      <StageEditor
        tab={{ ...tab, id: 'tab:room-detail:rooms:foyer' }}
        inlineStageId="room:foyer:hall"
      />,
    );
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    expect(config.recordId).toBe('room:foyer:hall');
    act(() => {
      emit(config, 'inline-move', { phase: 'begin', nodePath: ['sprite'] });
      emit(config, 'inline-move', { phase: 'release', position: [21, 37, 0] });
    });
    await act(async () => {
      await flushSpeculativeGestures();
    });
    const state = useProjectStore.getState().admittedProject!;
    const inline = state.rooms.foyer!.data.stages![1]!;
    expect('inline' in inline && inline.inline.nodes[0]!.transform?.position).toEqual([21, 37, 0]);
    expect(state.stages.hall!.data).toEqual(original);
    expect(useCommandStore.getState().history.entries.at(-1)?.originSaveUnitId).toBe(
      'record:rooms:foyer',
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().admittedProject!.rooms.foyer!.data.stages).toEqual(
      project.rooms.foyer!.data.stages,
    );
  });

  it('records viewport gestures and Inspector edits as keys until the preview plays or the tab changes', async () => {
    const project = structuredClone(useProjectStore.getState().admittedProject!);
    const sprite = project.stages.hall!.data.nodes[0]!;
    admitNativeRendererCommandFixture(project);
    const view = render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const record = () => screen.getByRole('button', { name: 'Record' });
    expect(record()).toBeDisabled();
    expect(record()).toHaveAccessibleDescription(/Animate/);
    view.unmount();

    sprite.motion = [{ id: 'fade', track: { kind: 'inline', id: 'fade' } }];
    project.stages.hall!.data.motionTracks = [
      {
        id: 'fade',
        durationMs: 1000,
        root: {
          type: 'keyframes',
          durationMs: 1000,
          target: ['sprite'],
          property: 'visible',
          frames: [{ timeMs: 0, value: true }],
        },
      },
    ];
    admitNativeRendererCommandFixture(project);
    const groupId = useWorkbenchStore.getState().activeGroupId;
    render(
      <WorkbenchEditorLocationProvider
        location={{ tabId: tab.id, groupId, isVisible: true, isActiveInGroup: true }}
      >
        <StageEditor tab={tab} />
      </WorkbenchEditorLocationProvider>,
    );
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    await waitFor(() => expect(record()).toBeEnabled());
    expect(record()).toHaveAttribute('aria-pressed', 'false');
    fireEvent.change(screen.getByLabelText('Preview time in milliseconds'), {
      target: { value: '500' },
    });
    fireEvent.click(record());
    expect(screen.getByText('Recording to fade at 500 ms')).toBeInTheDocument();

    const config = await editConfiguration();
    act(() => {
      emit(config, 'recorded', { phase: 'begin', nodePath: ['sprite'] });
      emit(config, 'recorded', { phase: 'release', position: [21, 37, 0] });
    });
    await act(async () => {
      await flushSpeculativeGestures();
    });
    const data = () => useProjectStore.getState().admittedProject!.stages.hall!.data;
    expect(data().nodes[0]!.transform).toEqual({ position: [0, 0, 0] });
    expect(data().motionTracks![0]!.root).toMatchObject({
      children: [
        { property: 'visible' },
        {
          property: 'position',
          frames: [
            { timeMs: 0, value: [0, 0, 0] },
            { timeMs: 500, value: [21, 37, 0] },
          ],
        },
      ],
    });
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    // The field shows the recorded pose and marks the key at the playhead.
    expect(
      await screen.findByRole('button', { name: 'Update the key for Position in fade' }),
    ).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Play' }));
    expect(record()).toHaveAttribute('aria-pressed', 'false');
    expect(screen.queryByText(/Recording to/)).not.toBeInTheDocument();

    fireEvent.click(record());
    expect(record()).toHaveAttribute('aria-pressed', 'true');
    try {
      act(() => useWorkbenchStore.setState({ activeGroupId: 'another-group' }));
      expect(record()).toHaveAttribute('aria-pressed', 'false');
    } finally {
      act(() => useWorkbenchStore.setState({ activeGroupId: groupId }));
    }
  });

  it('authors Stage continuity and neutral attachments through undoable commands', async () => {
    render(<StageEditor tab={tab} />);
    const data = () => useProjectStore.getState().admittedProject!.stages.hall.data;
    const continuity = screen.getByLabelText('Continuity');
    expect(continuity).toHaveValue('room-local');
    fireEvent.change(continuity, { target: { value: 'continuous' } });
    await waitFor(() => expect(data().continuity).toBe('continuous'));
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(screen.getByRole('button', { name: 'Input Regions' }));
    await waitFor(() =>
      expect(data().nodes[0].inputRegions).toEqual([
        { id: 'region', shape: 'rect', rect: { x: 0, y: 0, width: 10, height: 10 } },
      ]),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    fireEvent.click(screen.getByRole('button', { name: 'Drop Surface' }));
    await waitFor(() =>
      expect(data().nodes[0].dropSurface).toEqual({
        kind: 'canvas-region',
        bounds: { x: 0, y: 0, width: 10, height: 10 },
      }),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(data().nodes[0].dropSurface).toBeUndefined();
    expect(data().nodes[0].inputRegions).toBeUndefined();
    expect(data().continuity ?? 'room-local').toBe('room-local');
  });

  it('keeps model playback active while publishing the next Stage revision', async () => {
    const project = structuredClone(useProjectStore.getState().admittedProject!);
    project.stages.hall!.data.space = 'world-3d';
    const model = {
      asset: { $ref: { collection: 'assets', id: 'hero' } },
      expressionWeights: { happy: 0.7 },
    } as const;
    project.stages.hall!.data.nodes = [{ id: 'sprite', model }];
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Preview' }));
    await waitFor(() => expect(host.sample).toHaveBeenCalled());
    fireEvent.click(screen.getByRole('button', { name: 'Live' }));
    await waitFor(() => expect(host.controller.mock.calls.at(-1)?.[2]).toBe('play'));
    host.sample.mockClear();
    host.deferApply = true;
    await act(async () => {
      const result = await commitSpatialNodeField(
        'stages',
        'hall',
        ['sprite'],
        'model',
        model,
        { ...model, expressionWeights: { happy: 0.3 } },
        'Edit expression',
      );
      expect(result.ok).toBe(true);
    });
    expect(screen.getByRole('button', { name: 'Live' })).toBeDisabled();
    expect(host.controller.mock.calls.map((call) => call[2])).toEqual(['play']);
    expect(host.sample).not.toHaveBeenCalled();
    act(() => host.publish!());
    await act(async () => {
      await new Promise(requestAnimationFrame);
    });
    expect(host.controller.mock.calls.map((call) => call[2])).toEqual(['play']);
    expect(host.sample).not.toHaveBeenCalled();
    const timeline = within(screen.getByRole('region', { name: 'Motion Track timeline' }));
    fireEvent.change(timeline.getByRole('spinbutton'), { target: { value: '500' } });
    await waitFor(() => expect(host.sample.mock.calls.at(-1)?.[2]).toBe(500));
  });

  it.each(['acknowledged', 'rejected'] as const)(
    'reveals the first picture once the camera inset is %s and keeps it visible afterwards',
    async (outcome) => {
      let settle!: () => void;
      host.camera.mockImplementationOnce(
        () =>
          new Promise<void>((resolve, reject) => {
            settle = outcome === 'acknowledged' ? resolve : () => reject(new Error('rejected'));
          }),
      );
      const project = createAuthoringProject();
      project.stages.hall = {
        id: 'hall',
        label: 'Hall',
        data: { kind: 'stage', space: 'canvas-2d', nodes: [] },
      };
      admitNativeRendererCommandFixture(project);
      render(<StageEditor tab={tab} />);
      await waitFor(() => expect(settle).toBeTypeOf('function'));
      expect(host.configure.mock.calls.at(-1)?.[0]).not.toBeNull();
      expect(host.revealed).toBe(false);
      act(() => settle());
      await waitFor(() => expect(host.revealed).toBe(true));
      act(() => host.publish?.(`sha256:${'f'.repeat(64)}`));
      expect(host.revealed).toBe(true);
    },
  );

  it('samples the resident preview without authoring changes or a history entry', async () => {
    render(<StageEditor tab={tab} />);
    await waitFor(() => expect(host.sample).toHaveBeenCalled());
    const before = useProjectStore.getState().admittedProject;
    const historyBefore = useCommandStore.getState().nativeWorkingRevision;
    const entriesBefore = useCommandStore.getState().history.entries.length;
    const generation = host.sample.mock.calls.at(-1)![0];
    const firstSeq = host.sample.mock.calls.at(-1)![1];
    fireEvent.change(screen.getByRole('spinbutton'), { target: { value: '250' } });
    await waitFor(() =>
      expect(host.sample.mock.calls.at(-1)).toEqual([generation, expect.any(Number), 250]),
    );
    expect(host.sample.mock.calls.at(-1)![1]).toBeGreaterThan(firstSeq);
    fireEvent.click(screen.getByRole('button', { name: 'Live' }));
    await waitFor(() =>
      expect(host.sample.mock.calls.at(-1)).toEqual([generation, expect.any(Number), null]),
    );
    expect(useProjectStore.getState().admittedProject).toBe(before);
    expect(useCommandStore.getState().nativeWorkingRevision).toBe(historyBefore);
    expect(useCommandStore.getState().history.entries).toHaveLength(entriesBefore);
  });

  it('scrubs Stage Visual Hotspot Focus through the resident native preview without a record mutation', async () => {
    const project = structuredClone(useProjectStore.getState().admittedProject!);
    project.stages.hall!.data.nodes[0]!.visual = {
      kind: 'animation',
      animation: { $ref: { collection: 'animations', id: 'pulse' } },
      motionId: 'idle',
      playback: null,
    };
    admitNativeRendererCommandFixture(project);
    const focus = useHotspotFocusStore.getState();
    expect(focus.startStageVisual(tab.id, { stageId: 'hall', nodePath: ['sprite'] })).toBe(true);
    try {
      render(
        <HotspotFocusWorkspace
          tabId={tab.id}
          projectAssets={project.assets}
          createHotspot={() => {
            throw new Error('Legacy geometry creation is not available here');
          }}
        />,
      );
      await waitFor(() => expect(host.sample.mock.calls.at(-1)?.[2]).toBe(0));
      const generation = host.sample.mock.calls.at(-1)![0];
      const before = useProjectStore.getState().admittedProject;
      const nativeRevision = useCommandStore.getState().nativeWorkingRevision;
      fireEvent.change(screen.getByRole('slider', { name: 'Animation timeline' }), {
        target: { value: '75' },
      });
      await waitFor(() =>
        expect(host.sample.mock.calls.at(-1)).toEqual([generation, expect.any(Number), 75]),
      );
      expect(useProjectStore.getState().admittedProject).toBe(before);
      expect(useCommandStore.getState().nativeWorkingRevision).toBe(nativeRevision);
      expect(useCommandStore.getState().history.entries).toHaveLength(0);
    } finally {
      act(() => {
        focus.discard(tab.id);
      });
    }
  });

  it.each(['canvas-2d', 'world-3d'] as const)(
    'commits Text attachment bounds in %s, not node bounds',
    async (space) => {
      const project = createAuthoringProject();
      const original = { x: 0, y: 0, width: 100, height: 50 };
      project.stages.hall = {
        id: 'hall',
        label: 'Hall',
        data: {
          kind: 'stage',
          space,
          nodes: [
            {
              id: 'sprite',
              text: {
                content: { markup: 'plain', source: { kind: 'inline', text: 'Caption' } },
                bounds: original,
              },
            },
          ],
        },
      };
      admitNativeRendererCommandFixture(project);
      render(<StageEditor tab={tab} />);
      fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
      const config = await editConfiguration();
      const bounds = { x: 0, y: 0, width: 200, height: 75 };
      act(() => {
        emit(config, 'text-resize', { phase: 'begin', intentKind: 'bounds', nodePath: ['sprite'] });
        emit(config, 'text-resize', { phase: 'release', intent: { kind: 'bounds', bounds } });
      });
      await act(async () => {
        await flushSpeculativeGestures();
      });
      const node = () => useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!;
      expect(node().text?.bounds).toEqual(bounds);
      expect(node().bounds).toBeUndefined();
      await act(async () => {
        expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      });
      expect(node().text?.bounds).toEqual(original);
      const reveal = screen.getByLabelText('Reveal', { exact: true });
      fireEvent.change(reveal, { target: { value: '0.5' } });
      fireEvent.blur(reveal);
      await waitFor(() => expect(node().text?.reveal).toBe(0.5));
      expect(node().text?.bounds).toEqual(original);
    },
  );

  it('commits Model Node gestures as sparse additive overrides and preserves Stage transforms through Undo/Redo', async () => {
    const project = createAuthoringProject();
    project.materials.wood = {
      id: 'wood',
      label: 'Wood Material',
      data: defaultMaterialData('Wood Material', 'engine-3d-pbr'),
    };
    project.assets.paint = {
      id: 'paint',
      label: 'Paint',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/paint.png' },
        aliases: [],
        imageMetadata: { width: 1, height: 1, hasAlpha: false, orientation: 1 },
      },
    };
    project.assets.cabinet = {
      id: 'cabinet',
      label: 'Cabinet',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/cabinet.glb' },
        aliases: [],
        imageMetadata: null,
      },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [
          {
            id: 'sprite',
            transform: { position: [1, 2, 3] },
            model: {
              asset: { $ref: { collection: 'assets', id: 'cabinet' } },
              nodeOverrides: { Door: { mode: 'additive', position: [1, 0, 0], scale: [2, 2, 2] } },
            },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    const inspection = vi.fn<typeof window.noveltea.nativeProjectInspectModelAsset>(async () => ({
      ok: true,
      diagnostics: [],
      model: {
        sourceRevision: 'sha256:' + 'a'.repeat(64),
        defaultScene: 0,
        scenes: [{ name: 'Scene', roots: [0] }],
        nodes: [
          {
            name: 'Door',
            children: [],
            mesh: 0,
            textureMaterials: [0],
            camera: null,
            decomposable: true,
          },
        ],
        clips: [],
        cameras: [],
        materials: [{ name: 'Wood', alphaMode: 'opaque', doubleSided: false }],
        images: [],
        dependencies: [],
        bindings: [],
      },
    }));
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      writable: true,
      value: inspection,
    });
    try {
      render(<StageEditor tab={tab} />);
      fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
      const config = await editConfiguration();
      act(() => {
        emit(config, 'model-drag', {
          phase: 'begin',
          nodePath: ['sprite'],
          intentKind: 'model-node',
        });
        emit(config, 'model-drag', {
          phase: 'release',
          intent: { kind: 'model-node', key: 'Door', transform: { position: [3, 0, 0] } },
        });
      });
      await act(async () => {
        await flushSpeculativeGestures();
      });
      const read = () => useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!;
      expect(read().model?.nodeOverrides?.Door).toEqual({
        mode: 'additive',
        position: [3, 0, 0],
        scale: [2, 2, 2],
      });
      expect(read().transform?.position).toEqual([1, 2, 3]);
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
      expect(read().model?.nodeOverrides?.Door?.position).toEqual([1, 0, 0]);
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
      expect(read().model?.nodeOverrides?.Door?.position).toEqual([3, 0, 0]);
      const user = userEvent.setup({ delay: null });
      fireEvent.click(screen.getByRole('button', { name: /Materials & Node Overrides/i }));
      const chooseCombo = async (label: string, option: string | RegExp) => {
        await waitFor(() => expect(screen.getByRole('combobox', { name: label })).toBeEnabled());
        fireEvent.click(screen.getByRole('combobox', { name: label }));
        await user.click(await screen.findByRole('option', { name: option }));
      };
      await chooseCombo('Alpha mode', 'Mask');
      await waitFor(() =>
        expect(read().model?.materialOverrides?.Wood).toEqual({ alphaMode: 'mask' }),
      );
      await chooseCombo('Alpha mode', /Inherit/);
      await waitFor(() => expect(read().model?.materialOverrides).toBeUndefined());
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
      expect(read().model?.materialOverrides?.Wood).toEqual({ alphaMode: 'mask' });
      expect(read().model?.nodeOverrides?.Door?.position).toEqual([3, 0, 0]);
      materialResource.value = {
        resolved: { parameters: {} },
        derivedInterface: {
          uniforms: { u_amount: { type: 'float', default: 0.5, binding: null } },
          samplers: { s_noise: { type: 'texture2d', stage: 6, binding: null } },
        },
      };
      await chooseCombo('Material', 'Wood Material');
      await waitFor(() =>
        expect(read().model?.materialOverrides?.Wood?.material?.$ref.id).toBe('wood'),
      );
      const parameter = screen
        .getByText('u_amount', { exact: true })
        .closest<HTMLElement>('.grid')!;
      await waitFor(() =>
        expect(within(parameter).getByRole('button', { name: 'Override' })).toBeEnabled(),
      );
      fireEvent.click(within(parameter).getByRole('button', { name: 'Override' }));
      await waitFor(() =>
        expect(read().model?.materialOverrides?.Wood?.parameters?.u_amount).toEqual({
          type: 'float',
          source: { kind: 'literal', value: 0.5 },
        }),
      );
      const sampler = screen.getByText('s_noise', { exact: true }).closest<HTMLElement>('.grid')!;
      await waitFor(() =>
        expect(within(sampler).getByRole('button', { name: 'Override' })).toBeEnabled(),
      );
      fireEvent.click(within(sampler).getByRole('button', { name: 'Override' }));
      await waitFor(() =>
        expect(read().model?.materialOverrides?.Wood?.textures?.s_noise).toEqual({
          source: { $ref: { collection: 'assets', id: 'paint' } },
        }),
      );
      await chooseCombo('Material', /Inherit/);
      await waitFor(() =>
        expect(read().model?.materialOverrides?.Wood).toEqual({ alphaMode: 'mask' }),
      );
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
      expect(read().model?.materialOverrides?.Wood?.textures?.s_noise).toEqual({
        source: { $ref: { collection: 'assets', id: 'paint' } },
      });
    } finally {
      Reflect.deleteProperty(window.noveltea, 'nativeProjectInspectModelAsset');
    }
  });

  it('authors morph weights, visibility, layers and humanoid intents through Stage-owned history', async () => {
    const project = createAuthoringProject();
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
    project.assets.dance = {
      id: 'dance',
      label: 'Dance',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/dance.vrma' },
        aliases: [],
        imageMetadata: null,
      },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [{ id: 'sprite', model: { asset: { $ref: { collection: 'assets', id: 'hero' } } } }],
      },
    };
    admitNativeRendererCommandFixture(project);
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      writable: true,
      value: vi.fn(async (_session: string, _revision: number, id: string) => ({
        ok: true,
        diagnostics: [],
        model:
          id === 'dance'
            ? {
                sourceRevision: 'sha256:' + 'b'.repeat(64),
                defaultScene: null,
                animationOnly: true,
                scenes: [],
                nodes: [],
                clips: [],
                cameras: [],
                materials: [],
                images: [],
                dependencies: [],
                bindings: [],
                vrmaClips: [
                  { name: 'Dance', durationSeconds: 1, hasBoneTracks: true, expressions: [] },
                ],
              }
            : {
                sourceRevision: 'sha256:' + 'a'.repeat(64),
                meta: {
                  name: 'Hero',
                  version: '1',
                  authors: [],
                  licenseUrl: 'https://example.com',
                },
                humanoid: { bones: { head: 0 }, restHipsHeight: 1 },
                expressions: [
                  {
                    name: 'happy',
                    isBinary: false,
                    morphBindCount: 1,
                    colorBindCount: 0,
                    textureBindCount: 0,
                  },
                ],
                defaultScene: 0,
                scenes: [{ name: 'Scene', roots: [0] }],
                nodes: [
                  {
                    name: 'Head',
                    children: [],
                    mesh: 0,
                    textureMaterials: [],
                    camera: null,
                    decomposable: true,
                  },
                ],
                meshes: [
                  { morphTargets: [{ name: 'Smile', defaultWeight: 0, sparseDeltaCount: 3 }] },
                ],
                clips: [
                  {
                    name: 'Face',
                    durationSeconds: 1,
                    channels: [],
                    morphChannels: [{ node: 0, target: 0, interpolation: 'linear', keyCount: 2 }],
                  },
                  {
                    name: 'Idle',
                    durationSeconds: 1,
                    channels: [{ node: 0, path: 'rotation', interpolation: 'linear', keyCount: 2 }],
                  },
                ],
                cameras: [],
                materials: [],
                images: [],
                dependencies: [],
                bindings: [],
              },
      })),
    });
    try {
      render(<StageEditor tab={tab} />);
      fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
      const read = () =>
        useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!.model!;
      const initial = structuredClone(read());
      const user = userEvent.setup({ delay: null });
      const choose = async (
        label: string,
        option: string | RegExp,
        scope: Pick<typeof screen, 'getByRole'> = screen,
      ) => {
        await waitFor(() => expect(scope.getByRole('combobox', { name: label })).toBeEnabled());
        fireEvent.click(scope.getByRole('combobox', { name: label }));
        await user.click(await screen.findByRole('option', { name: option }));
      };
      expect(await screen.findByRole('button', { name: /^Expressions & Morphs/ })).toHaveAttribute(
        'aria-expanded',
        'true',
      );
      // Morphs show from the asset alone, but clips wait for the inspected model.
      expect(await screen.findByRole('button', { name: /^Clips & Audition/ })).toHaveAttribute(
        'aria-expanded',
        'true',
      );
      expect(screen.getByRole('combobox', { name: 'Exclude clip' })).toBeEnabled();
      await choose('Add morph', 'smile · Smile');
      await waitFor(() => expect(read().morphWeights).toEqual({ smile: 0 }));
      await waitFor(() => expect(screen.getByLabelText('smile')).toBeEnabled());
      fireEvent.change(screen.getByLabelText('smile'), { target: { value: '0.75' } });
      fireEvent.blur(screen.getByLabelText('smile'));
      await waitFor(() => expect(read().morphWeights).toEqual({ smile: 0.75 }));
      fireEvent.click(screen.getByRole('button', { name: /Materials & Node Overrides/i }));
      await choose('Add visibility override', 'Head');
      await waitFor(() => expect(read().nodeVisibility).toEqual({ Head: false }));
      await choose('Add initial clip', 'Idle');
      await waitFor(() => expect(read().clips).toEqual([{ clip: 'Idle' }]));
      await choose('Add initial clip', 'Face');
      await waitFor(() =>
        expect(read().clips).toEqual([{ clip: 'Idle' }, { clip: 'Face', layer: 1 }]),
      );
      const face = within(screen.getByRole('group', { name: 'Face' }));
      await choose('Blend mode', 'additive', face);
      await waitFor(() => expect(read().clips?.[1]?.mode).toBe('additive'));
      const final = structuredClone(read());
      for (let i = 0; i < 6; i++)
        await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
      expect(read()).toEqual(initial);
      for (let i = 0; i < 6; i++)
        await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
      expect(read()).toEqual(final);
      const historyBeforeAudition = useCommandStore.getState().history.entries.length;
      fireEvent.click(screen.getByRole('button', { name: 'Audition layers' }));
      await waitFor(() =>
        expect(host.inputs).toMatchObject({
          modelAudition: {
            nodePath: ['sprite'],
            assetId: 'hero',
            layers: [
              { clip: 'Idle', layer: 0 },
              { clip: 'Face', layer: 1, mode: 'additive' },
            ],
          },
        }),
      );
      const audition = within(screen.getByRole('group', { name: 'Audition controls' }));
      const auditionFace = within(audition.getByRole('group', { name: 'Face' }));
      const fade = auditionFace.getByLabelText('Fade (ms)');
      fireEvent.change(fade, { target: { value: '250' } });
      fireEvent.blur(fade);
      await waitFor(() =>
        expect(host.inputs).toMatchObject({
          modelAudition: { layers: [{ clip: 'Idle' }, { clip: 'Face', fadeMs: 250 }] },
        }),
      );
      await choose('Clips', 'Idle', auditionFace);
      await waitFor(() =>
        expect(host.inputs).toMatchObject({
          modelAudition: { layers: [{ clip: 'Idle' }, { clip: 'Idle', fadeMs: 250, layer: 1 }] },
        }),
      );
      expect(read()).toEqual(final);
      expect(useCommandStore.getState().history.entries).toHaveLength(historyBeforeAudition);
      fireEvent.click(screen.getByRole('button', { name: 'Preview' }));
      expect(host.inputs).not.toHaveProperty('modelAudition');
      expect(read()).toEqual(final);
      await choose('Add VRM expression', 'happy');
      await waitFor(() => expect(read().expressionWeights).toEqual({ happy: 0 }));
      await waitFor(() => expect(screen.getByLabelText('happy')).toBeEnabled());
      const timeline = within(screen.getByRole('region', { name: 'Motion Track timeline' }));
      fireEvent.change(timeline.getByRole('spinbutton'), { target: { value: '250' } });
      await waitFor(() => expect(host.sample.mock.calls.at(-1)?.[2]).toBe(250));
      host.sample.mockClear();
      host.deferApply = true;
      fireEvent.change(screen.getByLabelText('happy'), { target: { value: '0.7' } });
      fireEvent.blur(screen.getByLabelText('happy'));
      await waitFor(() => expect(read().expressionWeights).toEqual({ happy: 0.7 }));
      expect(timeline.getByRole('spinbutton')).toBeEnabled();
      fireEvent.change(timeline.getByRole('spinbutton'), { target: { value: '300' } });
      await waitFor(() => expect(host.sample.mock.calls.at(-1)?.[2]).toBe(300));
      fireEvent.change(timeline.getByRole('spinbutton'), { target: { value: '250' } });
      expect(host.sample).not.toHaveBeenCalledWith(expect.any(Number), expect.any(Number), null);
      host.deferApply = false;
      act(() => host.publish!());
      await waitFor(() => expect(host.sample.mock.calls.at(-1)?.[2]).toBe(250));
      fireEvent.click(screen.getByRole('button', { name: /Humanoid \(Gaze \/ IK \/ Spring\)/i }));
      const gaze = within(screen.getByRole('group', { name: 'Authoritative gaze' }));
      await choose('Target', 'Stage Node', gaze);
      fireEvent.click(gaze.getByRole('button', { name: 'Pick node in viewport' }));
      await waitFor(() =>
        expect(host.configure.mock.lastCall?.[0]).toMatchObject({
          tool: 'select',
          selectionPath: [],
        }),
      );
      const cancelledConfig = host.configure.mock.lastCall![0]!;
      fireEvent.keyDown(window, { key: 'Escape' });
      await waitFor(() => expect(host.configure.mock.lastCall?.[0]?.pickOnly).toBe(false));
      fireEvent.click(gaze.getByRole('button', { name: 'Pick node in viewport' }));
      await waitFor(() => expect(host.configure.mock.lastCall?.[0]?.pickOnly).toBe(true));
      const rightClickConfig = host.configure.mock.lastCall![0]!;
      fireEvent.pointerDown(window, { button: 2 });
      await waitFor(() => expect(host.configure.mock.lastCall?.[0]?.pickOnly).toBe(false));
      fireEvent.click(gaze.getByRole('button', { name: 'Pick node in viewport' }));
      await waitFor(() => expect(host.configure.mock.lastCall?.[0]?.pickOnly).toBe(true));
      const pickConfig = host.configure.mock.lastCall![0]!;
      expect(pickConfig.configurationId).not.toBe(rightClickConfig.configurationId);
      expect(pickConfig.configurationId).not.toBe(cancelledConfig.configurationId);
      void act(() =>
        dispatchStageViewportEvent(cancelledConfig.routeId, {
          version: 1,
          type: 'stage-viewport-selection',
          routeId: cancelledConfig.routeId,
          configurationId: cancelledConfig.configurationId,
          selectionPath: ['sprite'],
        }),
      );
      expect(gaze.getByRole('button', { name: 'Pick node in viewport' })).toHaveAttribute(
        'aria-pressed',
        'true',
      );
      void act(() =>
        dispatchStageViewportEvent(pickConfig.routeId, {
          version: 1,
          type: 'stage-viewport-selection',
          routeId: pickConfig.routeId,
          configurationId: pickConfig.configurationId,
          selectionPath: ['sprite'],
        }),
      );
      expect(gaze.getByRole('button', { name: 'Select Stage Node…' })).toHaveTextContent('sprite');
      expect(screen.getByRole('button', { name: 'sprite' })).toHaveAttribute(
        'aria-pressed',
        'true',
      );
      await choose('Target', 'Active camera', gaze);
      await waitFor(() => expect(read().gaze).toEqual({ kind: 'activeCamera' }));
      await waitFor(() => expect(screen.getByRole('button', { name: 'Add chain' })).toBeEnabled());
      fireEvent.click(screen.getByRole('button', { name: 'Add chain' }));
      expect(screen.queryByRole('button', { name: 'Apply IK' })).not.toBeInTheDocument();
      await waitFor(() => expect(read().ik).toMatchObject([{ binding: { limb: 'leftArm' } }]));
      const held = holdFirstNativeProjectPatch();
      const chain = within(screen.getByRole('group', { name: 'Chain 1' }));
      fireEvent.change(chain.getByLabelText('Weight'), { target: { value: '0.5' } });
      await waitFor(() => expect(held.isHeld()).toBe(true));
      fireEvent.change(chain.getByLabelText('World point X'), { target: { value: '3' } });
      fireEvent.change(gaze.getByLabelText('Smoothing (ms)'), { target: { value: '200' } });
      await act(async () => held.release());
      await waitFor(() =>
        expect(read().ik).toMatchObject([{ weight: 0.5, target: { position: [3, 0, 0] } }]),
      );
      await waitFor(() => expect(read().gaze).toMatchObject({ smoothMs: 200 }));

      await waitFor(() =>
        expect(screen.getByRole('combobox', { name: 'Add external VRMA clip' })).toBeEnabled(),
      );
      await choose('Add external VRMA clip', 'Dance · Dance');
      await waitFor(() =>
        expect(read().clips?.at(-1)).toMatchObject({
          clip: 'Dance',
          clipAsset: { $ref: { id: 'dance' } },
          layer: 2,
        }),
      );
      const humanoid = structuredClone(read());
      for (let i = 0; i < 8; i++)
        await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
      expect(read()).toEqual(final);
      for (let i = 0; i < 8; i++)
        await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
      expect(read()).toEqual(humanoid);
    } finally {
      Reflect.deleteProperty(window.noveltea, 'nativeProjectInspectModelAsset');
    }
    // About a dozen sequential select interactions: 10 to 15 seconds under CI coverage.
  }, 30_000);

  it('attaches a Model and promotes its root transform as one undoable command', async () => {
    const project = createAuthoringProject();
    project.assets.cabinet = {
      id: 'cabinet',
      label: 'Cabinet',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/cabinet.glb' },
        aliases: [],
        imageMetadata: null,
      },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [
          {
            id: 'sprite',
            transform: { position: [1, 2, 3] },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      writable: true,
      value: vi.fn(async () => ({
        ok: true,
        diagnostics: [],
        model: {
          sourceRevision: 'sha256:' + 'a'.repeat(64),
          defaultScene: 0,
          scenes: [{ name: 'Scene', roots: [0] }],
          nodes: [
            {
              name: 'Door',
              children: [],
              mesh: 0,
              textureMaterials: [],
              camera: null,
              decomposable: true,
              localMatrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 3, 4, 1],
            },
          ],
          clips: [],
          cameras: [],
          materials: [],
          images: [],
          dependencies: [],
          bindings: [],
        },
      })),
    });
    try {
      render(<StageEditor tab={tab} />);
      fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
      fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
      fireEvent.click(screen.getByRole('button', { name: '3D Model' }));
      fireEvent.click(await screen.findByRole('button', { name: /Cabinet/i }));
      const read = () => useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!;
      await waitFor(() => expect(read().model?.asset.$ref.id).toBe('cabinet'));
      const user = userEvent.setup({ delay: null });
      await waitFor(() =>
        expect(screen.getByRole('combobox', { name: 'Root transform' })).toBeEnabled(),
      );
      const entries = useCommandStore.getState().history.entries.length;
      fireEvent.click(screen.getByRole('combobox', { name: 'Root transform' }));
      await user.click(await screen.findByRole('option', { name: 'Stage' }));
      await waitFor(() => expect(read().model?.rootTransformMode).toBe('stage-owned'));
      expect(read().transform?.position).toEqual([3, 5, 7]);
      expect(useCommandStore.getState().history.entries).toHaveLength(entries + 1);
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
      expect(read().model?.rootTransformMode).toBeUndefined();
      expect(read().transform?.position).toEqual([1, 2, 3]);
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
      expect(read().model?.rootTransformMode).toBe('stage-owned');
      expect(read().transform?.position).toEqual([3, 5, 7]);
    } finally {
      Reflect.deleteProperty(window.noveltea, 'nativeProjectInspectModelAsset');
    }
  });

  it('commits named InputBox and Drop Surface viewport geometry without changing node transforms', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [
          {
            id: 'sprite',
            transform: { position: [1, 2, 3] },
            inputRegions: [
              { id: 'first', shape: 'box', minimum: [0, 0, 0], maximum: [1, 1, 1] },
              { id: 'second', shape: 'box', minimum: [2, 2, 2], maximum: [3, 3, 3], inputOrder: 4 },
            ],
            dropSurface: { kind: 'world-plane', bounds: { x: 0, y: 0, width: 1, height: 1 } },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const node = () => useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!;
    const original = structuredClone(node());
    const resize = async (
      dragId: string,
      geometry: Extract<ViewportGestureIntent, { kind: 'attachment' }>['geometry'],
    ) => {
      const config = await editConfiguration();
      act(() => {
        emit(config, dragId, { phase: 'begin', intentKind: 'attachment', nodePath: ['sprite'] });
        emit(config, dragId, { phase: 'release', intent: { kind: 'attachment', geometry } });
      });
      await act(async () => {
        await flushSpeculativeGestures();
      });
    };
    await resize('box', {
      kind: 'input-box',
      regionId: 'second',
      minimum: [2, 2, 2],
      maximum: [4, 5, 6],
    });
    expect(node().inputRegions).toEqual([
      original.inputRegions![0],
      { ...original.inputRegions![1], maximum: [4, 5, 6] },
    ]);
    const bounds = { x: -1, y: 0, width: 3, height: 1 };
    await resize('plane', { kind: 'drop-plane', bounds });
    expect(node().dropSurface).toEqual({ kind: 'world-plane', bounds });
    expect(node().transform).toEqual(original.transform);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(node()).toEqual(original);
  });

  it('authors timeline keyframes as single Stage-owned commands and undoes them', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Add track' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Segment tree' }));
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'Add keyframe' })).not.toBeDisabled(),
    );
    const tracks = () => useProjectStore.getState().admittedProject?.stages.hall?.data.motionTracks;
    expect(tracks()).toHaveLength(1);
    fireEvent.click(screen.getByRole('button', { name: 'Add keyframe' }));
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'Keyframe 1 ms' })).toBeInTheDocument(),
    );
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'Add keyframe' })).not.toBeDisabled(),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    expect(
      useCommandStore
        .getState()
        .history.entries.every((entry) => entry.originSaveUnitId === 'record:stages:hall'),
    ).toBe(true);
    const time = screen.getByLabelText('Keyframe time (ms)');
    fireEvent.change(time, { target: { value: '0' } });
    fireEvent.blur(time);
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(tracks()?.[0]?.root).toMatchObject({ frames: [{ timeMs: 0 }] });
  });

  it('authors Light Motion Track color and numeric channels through Stage history', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [{ id: 'sprite', light: { kind: 'spot' } }],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    fireEvent.click(screen.getByRole('button', { name: 'Add track' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Segment tree' }));
    const root = () =>
      useProjectStore.getState().admittedProject!.stages.hall!.data.motionTracks?.[0]?.root;
    const user = userEvent.setup({ delay: null });
    const choose = async (label: string, name: string) => {
      await waitFor(() => expect(screen.getByRole('combobox', { name: label })).toBeEnabled());
      fireEvent.click(screen.getByRole('combobox', { name: label }));
      await user.click(await screen.findByRole('option', { name }));
    };
    await choose('Property', 'lightColor');
    await waitFor(() =>
      expect(root()).toMatchObject({ property: 'lightColor', frames: [{ value: '#ffffff' }] }),
    );
    await choose('Property', 'lightIntensity');
    await waitFor(() =>
      expect(root()).toMatchObject({ property: 'lightIntensity', frames: [{ value: 1 }] }),
    );
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(root()).toMatchObject({ property: 'lightColor' });
  });

  it('authors a logical morph Motion Track lane and additive blend through history', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Add track' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Segment tree' }));
    const read = () =>
      useProjectStore.getState().admittedProject!.stages.hall!.data.motionTracks![0]!;
    await waitFor(() => expect(screen.getByLabelText('Model morph binding or name')).toBeEnabled());
    const selector = screen.getByLabelText('Model morph binding or name');
    fireEvent.change(selector, { target: { value: 'smile' } });
    fireEvent.blur(selector);
    await waitFor(() =>
      expect(read().root).toMatchObject({
        property: 'model-morph-weight',
        modelMorph: 'smile',
        frames: [{ timeMs: 0, value: 0 }],
      }),
    );
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read().root).toMatchObject({ property: 'position' });
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read().root).toMatchObject({ property: 'model-morph-weight', modelMorph: 'smile' });
    const user = userEvent.setup({ delay: null });
    await waitFor(() => expect(screen.getByRole('combobox', { name: 'Blend' })).toBeEnabled());
    fireEvent.click(screen.getByRole('combobox', { name: 'Blend' }));
    await user.click(await screen.findByRole('option', { name: 'additive' }));
    await waitFor(() => expect(read().blend).toBe('additive'));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read().blend ?? 'replace').toBe('replace');
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read().blend).toBe('additive');
  });

  it('commits a pointer retime once, cancels Escape and superseded drafts, and supports redo', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Add track' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Segment tree' }));
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'Add keyframe' })).not.toBeDisabled(),
    );
    const frames = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.motionTracks?.[0]?.root;
    const dot = screen.getByRole('button', { name: 'Keyframe 0 ms' });
    vi.spyOn(dot.parentElement!, 'getBoundingClientRect').mockReturnValue({
      width: 1000,
    } as DOMRect);
    fireEvent.pointerDown(dot, { button: 0, clientX: 0, pointerId: 1 });
    fireEvent.pointerMove(dot, { clientX: 200, pointerId: 1 });
    expect(frames()).toMatchObject({ frames: [{ timeMs: 0 }] });
    fireEvent.keyDown(dot, { key: 'Escape' });
    fireEvent.pointerUp(dot, { button: 0, clientX: 200, pointerId: 1 });
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    fireEvent.pointerDown(dot, { button: 0, clientX: 0, pointerId: 1 });
    fireEvent.pointerMove(dot, { clientX: 250, pointerId: 1 });
    fireEvent.pointerUp(dot, { button: 0, clientX: 250, pointerId: 1 });
    fireEvent.click(dot, { detail: 1 });
    await waitFor(() => expect(frames()).toMatchObject({ frames: [{ timeMs: 250 }] }));
    expect(screen.getByLabelText('Keyframe time (ms)')).toHaveValue(250);
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'Add keyframe' })).not.toBeDisabled(),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    const moved = screen.getByRole('button', { name: 'Keyframe 250 ms' });
    fireEvent.pointerDown(moved, { button: 0, clientX: 250, pointerId: 1 });
    fireEvent.pointerMove(moved, { clientX: 400, pointerId: 1 });
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    fireEvent.pointerUp(moved, { button: 0, clientX: 400, pointerId: 1 });
    expect(frames()).toMatchObject({ frames: [{ timeMs: 0 }] });
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(frames()).toMatchObject({ frames: [{ timeMs: 250 }] });
    const superseded = screen.getByRole('button', { name: 'Keyframe 250 ms' });
    fireEvent.pointerDown(superseded, { button: 0, clientX: 250, pointerId: 1 });
    fireEvent.pointerMove(superseded, { clientX: 700, pointerId: 1 });
    const entries = useCommandStore.getState().history.entries.length;
    // As in the viewport #669 reconciliation witness, advance the native
    // working revision before the stale pointer release is delivered.
    act(() =>
      useCommandStore.setState({
        nativeWorkingRevision: useCommandStore.getState().nativeWorkingRevision! + 1,
      }),
    );
    fireEvent.pointerUp(superseded, { button: 0, clientX: 700, pointerId: 1 });
    expect(frames()).toMatchObject({ frames: [{ timeMs: 250 }] });
    expect(useCommandStore.getState().history.entries).toHaveLength(entries);
    fireEvent.click(screen.getByRole('button', { name: 'Preview' }));
    expect(screen.getByRole('button', { name: 'Add keyframe' })).toBeDisabled();
  });

  it('shows stagger occurrences and analytic segments on the shared time axis', async () => {
    render(<StageEditor tab={tab} />);
    const enabled = async () =>
      waitFor(() => expect(screen.getByLabelText('Segment')).not.toBeDisabled());
    const setField = (label: string, value: string) => {
      const field = screen.getByLabelText(label);
      fireEvent.change(field, { target: { value } });
      fireEvent.blur(field);
    };
    fireEvent.click(screen.getByRole('button', { name: 'Add track' }));
    fireEvent.click(await screen.findByRole('button', { name: 'Segment tree' }));
    const user = userEvent.setup({ delay: null });
    await enabled();
    fireEvent.click(screen.getByRole('combobox', { name: 'Segment' }));
    await user.click(await screen.findByRole('option', { name: 'stagger' }));
    await waitFor(() => expect(screen.getByLabelText('Ordered targets (JSON)')).not.toBeDisabled());
    setField('Ordered targets (JSON)', '[ ["sprite"], ["other"] ]');
    await waitFor(() => expect(screen.getByTitle('other · position')).toBeInTheDocument());
    expect(screen.getByTitle('100–1100 ms')).toHaveStyle({ left: '9.090909090909092%' });
    expect(screen.getByTitle('100 ms · shared stagger template')).toBeInTheDocument();
    expect(screen.getAllByRole('button', { name: 'Keyframe 0 ms' })).toHaveLength(1);
    const segments = screen.getAllByRole('combobox', { name: 'Segment' });
    fireEvent.click(segments[1]!);
    await user.click(await screen.findByRole('option', { name: 'oscillate' }));
    await waitFor(() =>
      expect(screen.getByTitle('other · vertical oscillation')).toBeInTheDocument(),
    );
    expect(screen.getByTitle('sprite · vertical oscillation')).toBeInTheDocument();
    expect(
      useProjectStore.getState().admittedProject?.stages.hall?.data.motionTracks?.[0]?.root,
    ).toMatchObject({
      type: 'stagger',
      targets: [['sprite'], ['other']],
      children: [{ type: 'oscillate' }],
    });
    expect(screen.queryByTitle('100 ms · shared stagger template')).not.toBeInTheDocument();
  });

  it('writes exposed vector viewport handles to one Stage mount, not private nodes or siblings', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        inputs: {
          offset: { type: 'vec2', default: [1, 2], viewportHandle: true },
          size: { type: 'vec3', default: [1, 1, 1], viewportHandle: true },
          origin: { type: 'vec2', default: [0, 0], viewportHandle: true },
          privateOffset: { type: 'vec2', default: [0, 0] },
        },
        nodes: [
          {
            id: 'handle',
            bindings: {
              'transform.position': 'offset',
              'transform.scale': 'size',
              'transform.pivot': 'origin',
            },
          },
          { id: 'private', bindings: { 'transform.position': 'privateOffset' } },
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
          { id: 'first', composition: { $ref: { collection: 'compositions', id: 'panel' } } },
          {
            id: 'second',
            composition: { $ref: { collection: 'compositions', id: 'panel' } },
            inputs: { offset: [9, 10] },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    const config = () => host.configure.mock.calls.at(-1)![0]!;
    const path = ['first', 'composition:', 'handle'];
    const mount = () => useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!;
    const choose = async (name: string, tool: string) => {
      fireEvent.click(screen.getByRole('button', { name: 'first' }));
      fireEvent.click(screen.getByRole('button', { name: 'Edit ' + name + ' in viewport' }));
      await waitFor(() => expect(config()).toMatchObject({ nodePath: path, tool }));
    };
    await choose('offset', 'move');
    act(() => emit(config(), 'position', { phase: 'begin', nodePath: path }));
    act(() => emit(config(), 'position', { phase: 'update', position: [40, 50, 0] }));
    expect(mount().inputs).toBeUndefined();
    await act(async () => emit(config(), 'position', { phase: 'release', position: [40, 50, 0] }));
    await waitFor(() => expect(mount().inputs).toEqual({ offset: [40, 50] }));
    await choose('size', 'scale');
    act(() => emit(config(), 'size', { phase: 'begin', nodePath: path }));
    await act(async () =>
      emit(config(), 'size', { phase: 'release', transform: { scale: [2, 3, 1] } }),
    );
    await waitFor(() => expect(mount().inputs).toEqual({ offset: [40, 50], size: [2, 3, 1] }));
    await choose('origin', 'pivot');
    act(() => emit(config(), 'pivot', { phase: 'begin', nodePath: path }));
    await act(async () =>
      emit(config(), 'pivot', { phase: 'release', transform: { pivot: [7, 8, 0] } }),
    );
    await waitFor(() =>
      expect(mount().inputs).toEqual({ offset: [40, 50], size: [2, 3, 1], origin: [7, 8] }),
    );
    fireEvent.click(screen.getByRole('button', { name: 'move' }));
    await waitFor(() => expect(config().tool).toBe('move'));
    act(() => {
      emit(config(), 'private', { phase: 'begin', nodePath: ['first', 'composition:', 'private'] });
      emit(config(), 'private', { phase: 'release', position: [99, 99, 0] });
    });
    expect(useCommandStore.getState().history.entries).toHaveLength(3);
    expect(useProjectStore.getState().admittedProject?.compositions.panel).toEqual(
      project.compositions.panel,
    );
    expect(useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[1]).toEqual(
      project.stages.hall.data.nodes[1],
    );
    expect(
      useCommandStore
        .getState()
        .history.entries.every((entry) => entry.originSaveUnitId === 'record:stages:hall'),
    ).toBe(true);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(mount().inputs).toEqual({ offset: [40, 50], size: [2, 3, 1] });
    await choose('offset', 'move');
    act(() => {
      emit(config(), 'stale', { phase: 'begin', nodePath: path });
      useCommandStore.setState({
        nativeWorkingRevision: useCommandStore.getState().nativeWorkingRevision! + 1,
      });
      emit(config(), 'stale', { phase: 'release', position: [99, 99, 0] });
    });
    expect(mount().inputs?.offset).toEqual([40, 50]);
  });

  it('previews a mount input while dragging, saves once on release and restores a rejected edit', async () => {
    const project = createAuthoringProject();
    project.compositions.weather = {
      id: 'weather',
      label: 'Weather',
      data: {
        kind: 'composition',
        inputs: {
          rain: { type: 'number', default: 0, step: 1 },
          wind: { type: 'number', default: 0, step: 1 },
        },
        nodes: [],
      },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          { id: 'sky', composition: { $ref: { collection: 'compositions', id: 'weather' } } },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    const inputs = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[0]?.inputs;
    const history = () => useCommandStore.getState().history.entries.length;
    fireEvent.click(screen.getByRole('button', { name: 'sky' }));
    await screen.findByRole('textbox', { name: 'rain' });
    const drag = async (name: string, ops: unknown) => {
      host.transientPatch.mockClear();
      host.transientClear.mockClear();
      const handle = screen.getByText(name, { selector: '[data-scrub-handle]' });
      fireEvent.pointerDown(handle, { pointerId: 1, button: 0, buttons: 1, clientX: 100 });
      fireEvent.pointerMove(window, { pointerId: 1, buttons: 1, clientX: 120 });
      await waitFor(() => expect(host.transientPatch).toHaveBeenCalled());
      expect(host.transientPatch.mock.lastCall?.[0]).toMatchObject({ nodePath: ['sky'], ops });
    };
    const release = () => fireEvent.pointerUp(window, { pointerId: 1, clientX: 120 });

    const before = history();
    await drag('rain', [{ op: 'add', path: '/inputs', value: { rain: 5 } }]);
    expect(inputs()).toBeUndefined();
    release();
    await waitFor(() => expect(inputs()).toEqual({ rain: 5 }));
    expect(history()).toBe(before + 1);
    expect(host.transientClear).not.toHaveBeenCalled();

    await drag('wind', [{ op: 'add', path: '/inputs/wind', value: 5 }]);
    fireEvent.keyDown(window, { key: 'Escape' });
    await waitFor(() => expect(host.transientClear).toHaveBeenCalledTimes(1));
    expect(history()).toBe(before + 1);

    await drag('wind', [{ op: 'add', path: '/inputs/wind', value: 5 }]);
    const commit = window.noveltea.nativeProjectPatch as ReturnType<typeof vi.fn>;
    commit.mockImplementationOnce(() => Promise.reject(new Error('Rejected')));
    release();
    await waitFor(() => expect(host.transientClear).toHaveBeenCalledTimes(1));
    expect(inputs()).toEqual({ rain: 5 });
    expect(screen.getByRole('textbox', { name: 'wind' })).toHaveValue('0');
  });

  it('chooses, shows and removes a Global Property source of a mount input', async () => {
    const project = createAuthoringProject();
    project.compositions.weather = {
      id: 'weather',
      label: 'Weather',
      data: {
        kind: 'composition',
        inputs: { rain: { type: 'number', default: 0.25 } },
        nodes: [],
      },
    };
    const variable = (id: string, data: Partial<VariableData>) => {
      project.variables[id] = {
        id,
        label: id,
        data: { ...defaultVariableData('number'), ...data },
      };
    };
    variable('rain-level', { value: 0.5 });
    variable('storm-count', { type: 'integer', value: 2 });
    variable('is-night', { type: 'boolean', value: true });
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          { id: 'sky', composition: { $ref: { collection: 'compositions', id: 'weather' } } },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    const inputs = () =>
      useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[0]?.inputs;
    const rain = () => screen.getByRole('textbox', { name: 'rain' });
    fireEvent.click(screen.getByRole('button', { name: 'sky' }));
    await screen.findByRole('button', { name: 'rain source: Default value' });
    fireEvent.contextMenu(rain());
    fireEvent.click(await screen.findByText('Bind Property'));
    expect(await screen.findByText('storm-count')).toBeInTheDocument();
    expect(screen.queryByText('is-night')).toBeNull();
    fireEvent.click(screen.getByText('rain-level'));
    await waitFor(() =>
      expect(inputs()).toEqual({ rain: { kind: 'property', property: 'rain-level' } }),
    );
    await screen.findByRole('button', { name: 'rain source: Property rain-level' });
    expect(rain()).toHaveValue('0.5');
    expect(rain()).toHaveAttribute('readonly');
    fireEvent.contextMenu(rain());
    expect(await screen.findByText('Unbind')).toBeInTheDocument();
    fireEvent.click(screen.getByText('Reset Override'));
    await waitFor(() => expect(inputs()).toBeUndefined());
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
  });

  it.each(['stages', 'rooms'] as const)(
    'animates a field in one undo step, opens its lane and converts it, owned by %s',
    async (collection) => {
      const project = createAuthoringProject();
      const nodes = [
        { id: 'lamp', transform: { position: [4, 5, 0] as [number, number, number] } },
      ];
      if (collection === 'stages')
        project.stages.hall = {
          id: 'hall',
          label: 'Hall',
          data: { kind: 'stage', space: 'canvas-2d', nodes },
        };
      else
        project.rooms.foyer = {
          id: 'foyer',
          label: 'Foyer',
          data: {
            ...defaultRoomData('Foyer'),
            stages: [{ inline: { id: 'hall', space: 'canvas-2d', nodes } }],
          },
        };
      admitNativeRendererCommandFixture(project);
      render(
        collection === 'stages' ? (
          <StageEditor tab={tab} />
        ) : (
          <StageEditor
            tab={{ ...tab, id: 'tab:room-detail:rooms:foyer' }}
            inlineStageId="room:foyer:hall"
          />
        ),
      );
      const data = () => {
        const current = useProjectStore.getState().admittedProject!;
        const mounted = current.rooms.foyer?.data.stages?.[0];
        return mounted && 'inline' in mounted ? mounted.inline : current.stages.hall!.data;
      };
      const history = () => useCommandStore.getState().history.entries.length;
      const animate = async (item: string) => {
        fireEvent.contextMenu(screen.getByLabelText('Position X'));
        fireEvent.click(await screen.findByText('Animate'));
        fireEvent.click(await screen.findByText(item));
      };
      fireEvent.click(screen.getByRole('button', { name: 'lamp' }));
      // The preview must leave a paused sample to play the new loop.
      fireEvent.click(await screen.findByRole('button', { name: 'Scrub' }));
      await animate('Sway');
      await waitFor(() => expect(history()).toBe(1));
      expect(data().nodes[0]!.motion).toEqual([
        { id: 'lamp-position', track: { kind: 'inline', id: 'lamp-position' } },
      ]);
      expect(data().motionTracks).toMatchObject([
        {
          id: 'lamp-position',
          loop: 'loop',
          root: { target: ['lamp'], frames: [{ timeMs: 0, value: [4, 5, 0] }, {}, {}, {}] },
        },
      ]);
      await waitFor(() =>
        expect(
          screen.getByRole('button', { name: 'lamp · position keyframe 0 ms' }),
        ).toHaveAttribute('aria-pressed', 'true'),
      );
      await waitFor(() =>
        expect(screen.getByRole('button', { name: 'Live' })).toHaveAttribute(
          'aria-pressed',
          'true',
        ),
      );

      fireEvent.contextMenu(screen.getByLabelText('Position X'));
      fireEvent.click(await screen.findByText('Animate'));
      expect(await screen.findByRole('note')).toHaveTextContent(
        'Another Motion Track already replaces this field.',
      );
      expect(screen.getByText('Sway', { selector: '[role=menuitem]' })).toHaveAttribute(
        'aria-disabled',
        'true',
      );
      fireEvent.keyDown(document.activeElement!, { key: 'Escape' });
      fireEvent.keyDown(document.activeElement!, { key: 'Escape' });
      expect(history()).toBe(1);

      fireEvent.click(await screen.findByRole('button', { name: /^Save as reusable track/ }));
      await waitFor(() => expect(history()).toBe(2));
      const record = () =>
        useProjectStore.getState().admittedProject!['motion-tracks']['lamp-position'];
      const saved = record();
      expect(saved?.data.root).toMatchObject({ target: 'self' });
      expect(data().motionTracks).toBeUndefined();
      fireEvent.click(await screen.findByRole('button', { name: /^Make local copy/ }));
      await waitFor(() => expect(history()).toBe(3));
      expect(record()).toEqual(saved);
      expect(data().motionTracks).toMatchObject([{ root: { target: ['lamp'] } }]);

      await act(async () => {
        for (let step = 0; step < 3; ++step)
          expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      });
      expect(record()).toBeUndefined();
      expect(data().nodes).toEqual(nodes);
      expect(data().motionTracks).toBeUndefined();
    },
  );

  it('commits a native projected Composition drop in one undoable Stage command', async () => {
    render(<StageEditor tab={tab} />);
    expect(screen.getByRole('button', { name: 'Preview' })).toHaveAttribute(
      'aria-pressed',
      'false',
    );
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    const event = {
      version: 1 as const,
      type: 'stage-viewport-drop' as const,
      configurationId: config.configurationId,
      routeId: config.routeId,
      revision: config.revision,
      point: [123.5, -42] as [number, number],
      record: {
        collection: 'compositions' as const,
        id: 'panel',
        projectInstanceId: config.projectInstanceId,
      },
    };
    act(() => {
      dispatchStageViewportEvent(config.routeId, {
        ...event,
        revision: 'sha256:' + 'f'.repeat(64),
      });
    });
    expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
    await act(async () => {
      dispatchStageViewportEvent(config.routeId, event);
    });
    await waitFor(() =>
      expect(
        getJsonAtPointer(useProjectStore.getState().document, '/stages/hall/data/nodes/2'),
      ).toEqual({
        id: 'panel',
        transform: { position: [123.5, -42, 0] },
        composition: { $ref: { collection: 'compositions', id: 'panel' } },
      }),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    fireEvent.click(screen.getByRole('button', { name: 'Expand panel' }));
    fireEvent.click(screen.getByRole('button', { name: 'leaf (read-only)' }));
    await waitFor(() =>
      expect(host.configure.mock.lastCall?.[0]).toMatchObject({
        selectionPath: ['panel', 'composition:', 'leaf'],
        nodePath: [],
      }),
    );
    const readonly = host.configure.mock.lastCall![0]!;
    act(() =>
      emit(readonly, 'readonly', { phase: 'begin', nodePath: ['panel', 'composition:', 'leaf'] }),
    );
    expect(host.finish).toHaveBeenCalledWith(readonly.configurationId, 'readonly');
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    fireEvent.click(screen.getByRole('button', { name: 'Preview' }));
    await waitFor(() => expect(host.configure.mock.lastCall?.[0]).toBeNull());
    fireEvent.click(screen.getByRole('button', { name: 'Preview' }));
    await waitFor(() =>
      expect(host.configure.mock.lastCall?.[0]).toMatchObject({
        selectionPath: ['panel', 'composition:', 'leaf'],
        nodePath: [],
      }),
    );
    fireEvent.click(screen.getByRole('button', { name: /^panel$/ }));
    const offset = screen.getByRole('textbox', { name: 'offset X' });
    expect(offset).toHaveValue('1');
    fireEvent.focus(offset);
    fireEvent.change(offset, { target: { value: '5' } });
    fireEvent.keyDown(offset, { key: 'Enter' });
    await waitFor(() =>
      expect(
        getJsonAtPointer(
          useProjectStore.getState().document,
          '/stages/hall/data/nodes/2/inputs/offset',
        ),
      ).toEqual([5, 2]),
    );
    expect(
      useProjectStore.getState().admittedProject?.compositions.panel?.data.inputs?.offset.default,
    ).toEqual([1, 2]);
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    fireEvent.contextMenu(screen.getByRole('textbox', { name: 'offset X' }));
    fireEvent.click(await screen.findByText('Reset Override'));
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.stages.hall?.data.nodes[2]?.inputs,
      ).toBeUndefined(),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(3);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().admittedProject?.stages.hall?.data.nodes).toHaveLength(2);
  });

  it.each([
    {
      collection: 'assets' as const,
      id: 'clip',
      bounds: { x: -320, y: -180, width: 640, height: 360 },
      visual: {
        kind: 'video',
        video: { $ref: { collection: 'assets', id: 'clip' } },
        startMs: 0,
        endMs: null,
        autoplay: true,
        speed: 1,
        loop: true,
        transparency: { mode: 'auto' },
        filtering: 'linear',
      },
    },
    {
      collection: 'assets' as const,
      id: 'logo',
      bounds: { x: -200, y: -100, width: 400, height: 200 },
      visual: { kind: 'image', image: { $ref: { collection: 'assets', id: 'logo' } } },
    },
    {
      collection: 'animations' as const,
      id: 'pulse',
      bounds: { x: -8, y: -16, width: 16, height: 32 },
      visual: {
        kind: 'animation',
        animation: { $ref: { collection: 'animations', id: 'pulse' } },
        motionId: null,
        playback: null,
      },
    },
  ])('places a $collection record centered at its native projected point', async (entry) => {
    if (entry.collection === 'animations' || entry.id === 'clip') {
      const project = structuredClone(useProjectStore.getState().admittedProject!);
      project.assets.clip = {
        id: 'clip',
        label: 'Clip',
        data: {
          kind: 'video',
          source: { type: 'project-file', path: 'assets/video/clip.mp4' },
          aliases: [],
          imageMetadata: null,
        },
      };
      if (entry.id === 'clip') {
        project.animations = {};
        vi.mocked(window.noveltea.videoPreparationStatus).mockResolvedValueOnce({
          state: 'preparing',
          displaySize: { width: 640, height: 360 },
        });
      } else
        project.animations.pulse!.data.motions = [
          {
            id: 'idle',
            kind: 'video',
            markers: [],
            video: { $ref: { collection: 'assets', id: 'clip' } },
          },
        ];
      admitNativeRendererCommandFixture(project);
    }
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    await act(async () => {
      dispatchStageViewportEvent(config.routeId, {
        version: 1,
        type: 'stage-viewport-drop',
        configurationId: config.configurationId,
        routeId: config.routeId,
        revision: config.revision,
        point: [123.5, -42],
        record: {
          collection: entry.collection,
          id: entry.id,
          projectInstanceId: config.projectInstanceId,
        },
      });
    });
    await waitFor(() =>
      expect(
        getJsonAtPointer(useProjectStore.getState().document, '/stages/hall/data/nodes/2'),
      ).toEqual({
        id: entry.id,
        transform: { position: [123.5, -42, 0] },
        bounds: entry.bounds,
        visual: entry.visual,
      }),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().admittedProject?.stages.hall?.data.nodes).toHaveLength(2);
    if (entry.id === 'logo') return;
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    fireEvent.click(screen.getByRole('button', { name: entry.id }));
    await waitFor(() =>
      expect(host.configure.mock.calls.at(-1)?.[0]?.nodePath).toEqual([entry.id]),
    );
    const drag = host.configure.mock.calls.at(-1)![0]!;
    act(() => {
      emit(drag, 'movie', { phase: 'begin' });
      emit(drag, 'movie', { phase: 'update', position: [48, 12, 0] });
    });
    act(() => host.publish?.('sha256:' + 'f'.repeat(64)));
    expect(screen.getByLabelText('Position X')).toHaveValue('48');
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    await act(async () => {
      emit(drag, 'movie', { phase: 'release', position: [48, 12, 0] });
      await flushSpeculativeGestures();
    });
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    expect(useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[2]).toMatchObject({
      id: entry.id,
      bounds: entry.bounds,
      visual: entry.visual,
      transform: { position: [48, 12, 0] },
    });
  });

  it('commits a marquee group and a consecutive bounds resize as separate atomic history entries', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    host.deferApply = true;
    const patch = vi.mocked(window.noveltea.nativeProjectPatch);
    const original = patch.getMockImplementation()!;
    let acknowledge!: () => void;
    const gate = new Promise<void>((resolve) => {
      acknowledge = resolve;
    });
    patch.mockImplementationOnce(async (...args) => {
      await gate;
      return original(...args);
    });
    act(() => {
      dispatchStageViewportEvent(config.routeId, {
        version: 1,
        type: 'stage-viewport-selection',
        routeId: config.routeId,
        configurationId: config.configurationId,
        selectionPath: ['other'],
        selectionPaths: [['sprite'], ['other']],
      });
    });
    expect(screen.getByRole('button', { name: 'sprite' }).getAttribute('aria-pressed')).toBe(
      'true',
    );
    expect(screen.getByRole('button', { name: 'other' }).getAttribute('aria-pressed')).toBe('true');
    const group: ViewportGestureIntent = {
      kind: 'group',
      transforms: [
        { nodePath: ['sprite'], transform: { position: [10, 0, 0] } },
        { nodePath: ['other'], transform: { position: [11, 2, 0] } },
      ],
    };
    const bounds = { x: 0, y: 0, width: 30, height: 20 };
    act(() => {
      emit(config, 'group', {
        phase: 'begin',
        intentKind: 'group',
        nodePaths: [['sprite'], ['other']],
      });
      emit(config, 'group', { phase: 'release', intent: group });
    });
    await waitFor(() => expect(patch).toHaveBeenCalledTimes(1));
    act(() => {
      emit(config, 'resize', { phase: 'begin', intentKind: 'bounds', nodePath: ['sprite'] });
      emit(config, 'resize', { phase: 'update', intent: { kind: 'bounds', bounds } });
    });
    fireEvent.click(screen.getByRole('button', { name: '2D Layering' }));
    expect(screen.getByLabelText('Bounds X')).toHaveValue('0');
    expect(screen.getByLabelText('Bounds Y')).toHaveValue('0');
    expect(screen.getByLabelText('Bounds Width')).toHaveValue('30');
    expect(screen.getByLabelText('Bounds Height')).toHaveValue('20');
    expect(patch).toHaveBeenCalledTimes(1);
    await act(async () => {
      emit(config, 'resize', { phase: 'release', intent: { kind: 'bounds', bounds } });
      acknowledge();
      await flushSpeculativeGestures();
    });
    expect(patch.mock.calls.map((call) => call[1])).toEqual([0, 1]);
    expect(patch.mock.calls[0]?.[2]).toHaveLength(2);
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([10, 0, 0]);
    expect(
      getJsonAtPointer(
        useProjectStore.getState().document,
        '/stages/hall/data/nodes/1/transform/position',
      ),
    ).toEqual([11, 2, 0]);
    expect(
      getJsonAtPointer(useProjectStore.getState().document, '/stages/hall/data/nodes/0/bounds'),
    ).toEqual(bounds);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([0, 0, 0]);
    expect(
      getJsonAtPointer(
        useProjectStore.getState().document,
        '/stages/hall/data/nodes/1/transform/position',
      ),
    ).toEqual([1, 2, 0]);
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(
      getJsonAtPointer(useProjectStore.getState().document, '/stages/hall/data/nodes/0/bounds'),
    ).toEqual(bounds);
  });

  it('commits World3D group rotation and consecutive scaling as atomic sparse edits', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [
          { id: 'sprite', transform: { position: [-1, 0, 0], scale: [-1, 2, 1] } },
          { id: 'other', transform: { position: [1, 0, 0], scale: [1, 1, 1] } },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    host.deferApply = true;
    const patch = vi.mocked(window.noveltea.nativeProjectPatch);
    const original = patch.getMockImplementation()!;
    let acknowledge!: () => void;
    const gate = new Promise<void>((resolve) => {
      acknowledge = resolve;
    });
    patch.mockImplementationOnce(async (...args) => {
      await gate;
      return original(...args);
    });
    const release = (
      id: string,
      transforms: Extract<ViewportGestureIntent, { kind: 'group' }>['transforms'],
    ) => {
      emit(config, id, {
        phase: 'begin',
        intentKind: 'group',
        nodePaths: [['sprite'], ['other']],
      });
      emit(config, id, { phase: 'release', intent: { kind: 'group', transforms } });
    };
    act(() =>
      release('group-rotate', [
        { nodePath: ['sprite'], transform: { position: [0, -1, 0], rotationDeg: [0, 0, 90] } },
        { nodePath: ['other'], transform: { position: [0, 1, 0], rotationDeg: [0, 0, 90] } },
      ]),
    );
    await waitFor(() => expect(patch).toHaveBeenCalledTimes(1));
    act(() =>
      release('group-scale', [
        { nodePath: ['sprite'], transform: { position: [0, -2, 0], scale: [-2, 4, 2] } },
        { nodePath: ['other'], transform: { position: [0, 2, 0], scale: [2, 2, 2] } },
      ]),
    );
    expect(patch).toHaveBeenCalledTimes(1);
    await act(async () => {
      acknowledge();
      await flushSpeculativeGestures();
    });
    expect(patch.mock.calls.map((call) => call[1])).toEqual([0, 1]);
    expect(patch.mock.calls.map((call) => call[2].length)).toEqual([2, 2]);
    const transforms = () =>
      useProjectStore
        .getState()
        .admittedProject?.stages.hall?.data.nodes.map((node) => node.transform);
    expect(transforms()).toEqual([
      { position: [0, -2, 0], rotationDeg: [0, 0, 90], scale: [-2, 4, 2] },
      { position: [0, 2, 0], rotationDeg: [0, 0, 90], scale: [2, 2, 2] },
    ]);
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(transforms()?.map((transform) => transform?.position)).toEqual([
      [0, -1, 0],
      [0, 1, 0],
    ]);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(transforms()).toEqual([
      { position: [-1, 0, 0], scale: [-1, 2, 1] },
      { position: [1, 0, 0], scale: [1, 1, 1] },
    ]);
  });

  it('rejects a Canvas2D group rotation without a native patch', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    await act(async () => {
      emit(config, 'group', {
        phase: 'begin',
        intentKind: 'group',
        nodePaths: [['sprite'], ['other']],
      });
      emit(config, 'group', {
        phase: 'release',
        intent: {
          kind: 'group',
          transforms: [
            { nodePath: ['sprite'], transform: { position: [0, 1, 0], rotationDeg: [0, 0, 90] } },
            { nodePath: ['other'], transform: { position: [0, 2, 0], rotationDeg: [0, 0, 90] } },
          ],
        },
      });
      await flushSpeculativeGestures();
    });
    expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
  });

  it('rejects a group with a missing member without a partial native patch', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    await act(async () => {
      emit(config, 'group', {
        phase: 'begin',
        intentKind: 'group',
        nodePaths: [['sprite'], ['other']],
      });
      emit(config, 'group', {
        phase: 'release',
        intent: {
          kind: 'group',
          transforms: [{ nodePath: ['sprite'], transform: { position: [10, 0, 0] } }],
        },
      });
      await flushSpeculativeGestures();
    });
    expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
  });

  it('cancels speculative bounds on Escape/focus cancellation and remount without history', async () => {
    const view = render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    const bounds = { x: -4, y: -2, width: 44, height: 22 };
    const original = { x: 0, y: 0, width: 10, height: 10 };
    const begin = (id: string) => {
      emit(config, id, { phase: 'begin', intentKind: 'bounds', nodePath: ['sprite'] });
      emit(config, id, { phase: 'update', intent: { kind: 'bounds', bounds } });
    };
    fireEvent.click(screen.getByRole('button', { name: '2D Layering' }));
    act(() => begin('cancelled'));
    expect(screen.getByLabelText('Bounds X')).toHaveValue('-4');
    expect(screen.getByLabelText('Bounds Y')).toHaveValue('-2');
    expect(screen.getByLabelText('Bounds Width')).toHaveValue('44');
    expect(screen.getByLabelText('Bounds Height')).toHaveValue('22');
    act(() => {
      emit(config, 'cancelled', { phase: 'cancel' });
      emit(config, 'cancelled', { phase: 'release', intent: { kind: 'bounds', bounds } });
    });
    expect(screen.getByLabelText('Bounds X')).toHaveValue('0');
    expect(screen.getByLabelText('Bounds Y')).toHaveValue('0');
    expect(screen.getByLabelText('Bounds Width')).toHaveValue('10');
    expect(screen.getByLabelText('Bounds Height')).toHaveValue('10');
    act(() => begin('remount'));
    expect(screen.getByLabelText('Bounds X')).toHaveValue('-4');
    expect(screen.getByLabelText('Bounds Width')).toHaveValue('44');
    view.unmount();
    act(() => emit(config, 'remount', { phase: 'release', intent: { kind: 'bounds', bounds } }));
    await flushSpeculativeGestures();
    expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
    expect(
      getJsonAtPointer(useProjectStore.getState().document, '/stages/hall/data/nodes/0/bounds'),
    ).toEqual(original);
  });

  it('streams Inspector readouts, commits release once and cancels before history Undo', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    act(() => {
      emit(config, 'one', { phase: 'begin' });
      emit(config, 'one', { phase: 'update', position: [30, 40, 0] });
    });
    expect(screen.getByLabelText('Position X')).toHaveValue('30');
    expect(screen.getByLabelText('Position Y')).toHaveValue('40');
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([0, 0, 0]);
    expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
    await act(async () => emit(config, 'one', { phase: 'release', position: [30, 40, 0] }));
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([30, 40, 0]),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    const current = await editConfiguration();
    expect(current.configurationId).toBe(config.configurationId);
    act(() => emit(current, 'two', { phase: 'begin' }));
    act(() => emit(current, 'two', { phase: 'update', position: [99, 99, 0] }));
    await act(async () => {
      const undo = useCommandStore.getState().undoAsync();
      emit(current, 'two', { phase: 'release', position: [99, 99, 0] });
      expect((await undo).ok).toBe(true);
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([0, 0, 0]);
    expect(window.noveltea.nativeProjectPatch).toHaveBeenCalledTimes(2);
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
  });

  it('selects and transforms a previously unselected node in one native gesture', async () => {
    render(<StageEditor tab={tab} />);
    await waitFor(() => expect(host.configure.mock.calls.at(-1)?.[0]?.nodePath).toEqual([]));
    const config = host.configure.mock.calls.at(-1)![0]!;
    host.configure.mockClear();
    act(() => emit(config, 'picked', { phase: 'begin', nodePath: ['sprite'] }));
    expect(screen.getByRole('button', { name: 'sprite' })).toHaveAttribute('aria-pressed', 'true');
    act(() => emit(config, 'picked', { phase: 'update', position: [20, 30, 0] }));
    expect(screen.getByLabelText('Position X')).toHaveValue('20');
    expect(screen.getByLabelText('Position Y')).toHaveValue('30');
    expect(host.configure).not.toHaveBeenCalled();
    expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
    await act(async () => emit(config, 'picked', { phase: 'release', position: [20, 30, 0] }));
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([20, 30, 0]);
    expect(window.noveltea.nativeProjectPatch).toHaveBeenCalledTimes(1);
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    expect(host.configure).not.toHaveBeenCalled();
  });

  it('rejects a release when the native working revision changes during the gesture', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    act(() => emit(config, 'stale', { phase: 'begin' }));
    // Simulate native reconciliation advancing its working revision before
    // the old gesture's pointer release reaches the renderer.
    act(() => {
      useCommandStore.setState({ nativeWorkingRevision: 1 });
      emit(config, 'stale', { phase: 'release', position: [99, 99, 0] });
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([0, 0, 0]);
    expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
  });

  it('keeps an active gesture through a revision-preserving working-source probe', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    act(() => {
      emit(config, 'probe', { phase: 'begin' });
      useCommandStore.setState({
        nativeMutationPending: true,
        nativeWorkingSourceProbePending: true,
      });
      emit(config, 'probe', { phase: 'update', position: [12, 0, 0] });
    });
    expect(screen.getByLabelText('Position X')).toHaveValue('12');
    expect(screen.getByLabelText('Position Y')).toHaveValue('0');
    await act(async () => {
      useCommandStore.setState({
        nativeMutationPending: false,
        nativeWorkingSourceProbePending: false,
      });
      emit(config, 'probe', { phase: 'release', position: [12, 0, 0] });
      await flushSpeculativeGestures();
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([12, 0, 0]);
    expect(window.noveltea.nativeProjectPatch).toHaveBeenCalledTimes(1);
  });

  it('samples consecutive releases before native acknowledgment and drains FIFO before Undo', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    host.deferApply = true;
    const patch = vi.mocked(window.noveltea.nativeProjectPatch);
    const original = patch.getMockImplementation()!;
    let acknowledge!: () => void;
    const gate = new Promise<void>((resolve) => {
      acknowledge = resolve;
    });
    patch.mockImplementationOnce(async (...args) => {
      await gate;
      return original(...args);
    });
    act(() => {
      emit(config, 'one', { phase: 'begin' });
      emit(config, 'one', { phase: 'release', position: [10, 0, 0] });
    });
    await waitFor(() => expect(patch).toHaveBeenCalledTimes(1));
    act(() => {
      emit(config, 'two', { phase: 'begin' });
      emit(config, 'two', { phase: 'release', position: [20, 0, 0] });
      emit(config, 'three', { phase: 'begin' });
      emit(config, 'three', { phase: 'update', position: [30, 0, 0] });
    });
    expect(screen.getByLabelText('Position X')).toHaveValue('30');
    expect(screen.getByLabelText('Position Y')).toHaveValue('0');
    expect(patch).toHaveBeenCalledTimes(1);
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([0, 0, 0]);
    await act(async () => {
      const undo = useCommandStore.getState().undoAsync();
      emit(config, 'three', { phase: 'release', position: [30, 0, 0] });
      acknowledge();
      expect((await undo).ok).toBe(true);
    });
    expect(patch.mock.calls.map((call) => call[1])).toEqual([0, 1, 2]);
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([10, 0, 0]);
  });

  it('commits a visual-preserving pivot pair atomically across queued releases and history', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    fireEvent.click(screen.getByRole('button', { name: 'Pivot Edit' }));
    await waitFor(() => expect(host.configure.mock.calls.at(-1)?.[0]?.pivotEdit).toBe(true));
    const config = await editConfiguration();
    host.deferApply = true;
    const patch = vi.mocked(window.noveltea.nativeProjectPatch);
    const original = patch.getMockImplementation()!;
    let acknowledge!: () => void;
    const gate = new Promise<void>((resolve) => {
      acknowledge = resolve;
    });
    patch.mockImplementationOnce(async (...args) => {
      await gate;
      return original(...args);
    });
    const transform = '/stages/hall/data/nodes/0/transform';
    const first: ViewportTransform = { position: [10, 20, 0], pivot: [10, 20, 0] };
    const second: ViewportTransform = { position: [15, 25, 0], pivot: [15, 25, 0] };
    act(() => {
      emit(config, 'first', { phase: 'begin' });
      emit(config, 'first', { phase: 'update', transform: first });
    });
    expect(patch).not.toHaveBeenCalled();
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
    await act(async () => emit(config, 'first', { phase: 'release', transform: first }));
    await waitFor(() => expect(patch).toHaveBeenCalledTimes(1));
    act(() => {
      emit(config, 'second', { phase: 'begin' });
      emit(config, 'second', { phase: 'release', transform: second });
      emit(config, 'cancelled', { phase: 'begin' });
      emit(config, 'cancelled', {
        phase: 'update',
        transform: { position: [99, 99, 0], pivot: [99, 99, 0] },
      });
      emit(config, 'cancelled', { phase: 'cancel' });
    });
    expect(patch).toHaveBeenCalledTimes(1);
    await act(async () => {
      acknowledge();
      await flushSpeculativeGestures();
    });
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual(second),
    );
    expect(patch.mock.calls.map((call) => call[1])).toEqual([0, 1]);
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual(first);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual({
      position: [0, 0, 0],
    });
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual(first);
  });

  it('flushes released gestures for the Stage owner, without committing an active drag', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    host.deferApply = true;
    const patch = vi.mocked(window.noveltea.nativeProjectPatch);
    const original = patch.getMockImplementation()!;
    let acknowledge!: () => void;
    const gate = new Promise<void>((resolve) => {
      acknowledge = resolve;
    });
    patch.mockImplementationOnce(async (...args) => {
      await gate;
      return original(...args);
    });
    act(() => {
      emit(config, 'one', { phase: 'begin' });
      emit(config, 'one', { phase: 'release', position: [10, 0, 0] });
      emit(config, 'two', { phase: 'begin' });
      emit(config, 'two', { phase: 'release', position: [20, 0, 0] });
      emit(config, 'three', { phase: 'begin' });
      emit(config, 'three', { phase: 'update', position: [30, 0, 0] });
    });
    await waitFor(() => expect(patch).toHaveBeenCalledTimes(1));
    await act(async () => {
      let flushed = false;
      const barrier = flushSpeculativeGestures(new Set(['record:stages:hall'])).then(() => {
        flushed = true;
      });
      expect(host.finish).toHaveBeenCalledWith(config.configurationId, 'three');
      await Promise.resolve();
      expect(flushed).toBe(false);
      acknowledge();
      await barrier;
      expect(flushed).toBe(true);
    });
    expect(patch.mock.calls.map((call) => call[1])).toEqual([0, 1]);
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([20, 0, 0]);
  });

  it('retires the earlier applied overlay without retiring a newer acknowledged gesture', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    host.deferApply = true;
    await act(async () => {
      emit(config, 'one', { phase: 'begin' });
      emit(config, 'one', { phase: 'release', position: [10, 0, 0] });
      await flushSpeculativeGestures();
    });
    const earlier = host.prepareRetirement?.(1);
    expect(earlier?.ids).toEqual(['one']);
    await act(async () => {
      emit(config, 'two', { phase: 'begin' });
      emit(config, 'two', { phase: 'release', position: [20, 0, 0] });
      await flushSpeculativeGestures();
    });
    expect(host.prepareRetirement?.(2)?.ids).toEqual(['one', 'two']);
    act(() => earlier?.acknowledge());
    expect(host.prepareRetirement?.(2)?.ids).toEqual(['two']);
    expect(screen.getByLabelText('Position X')).toHaveValue('20');
    expect(screen.getByLabelText('Position Y')).toHaveValue('0');
    act(() => earlier?.acknowledge());
    expect(host.prepareRetirement?.(2)?.ids).toEqual(['two']);
    act(() => host.prepareRetirement?.(2)?.acknowledge());
    expect(host.prepareRetirement?.(2)?.ids).toEqual([]);
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([20, 0, 0]);
  });

  it('admits the next gesture immediately after the preview retires the last acknowledged overlay', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    host.deferApply = true;
    await act(async () => {
      emit(config, 'one', { phase: 'begin' });
      emit(config, 'one', { phase: 'release', position: [10, 0, 0] });
      await flushSpeculativeGestures();
    });
    expect(host.prepareRetirement?.(1)?.ids).toEqual(['one']);
    // Deliver the new native proof and the following gesture in one React
    // batch: a state-only proof is still stale when the begin event arrives.
    await act(async () => {
      host.publish?.();
      expect(host.prepareRetirement?.(1)?.ids).toEqual([]);
      emit(config, 'two', { phase: 'begin' });
      emit(config, 'two', { phase: 'release', position: [20, 0, 0] });
      await flushSpeculativeGestures();
    });
    expect(window.noveltea.nativeProjectPatch).toHaveBeenCalledTimes(2);
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([20, 0, 0]);
  });

  it('drops dependent releases and cancels active input when the first command fails', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    host.deferApply = true;
    const patch = vi.mocked(window.noveltea.nativeProjectPatch);
    let reject!: (error: Error) => void;
    patch.mockImplementationOnce(
      () =>
        new Promise((_resolve, rejectPromise) => {
          reject = rejectPromise;
        }),
    );
    act(() => {
      emit(config, 'one', { phase: 'begin' });
      emit(config, 'one', { phase: 'release', position: [10, 0, 0] });
    });
    await waitFor(() => expect(patch).toHaveBeenCalledTimes(1));
    act(() => {
      emit(config, 'two', { phase: 'begin' });
      emit(config, 'two', { phase: 'release', position: [20, 0, 0] });
      emit(config, 'three', { phase: 'begin' });
      emit(config, 'three', { phase: 'update', position: [30, 0, 0] });
    });
    await act(async () => reject(new Error('Native patch failed')));
    await waitFor(() => expect(host.clear).toHaveBeenCalledWith(config.configurationId));
    expect(host.finish).toHaveBeenCalledWith(config.configurationId, 'three');
    expect(patch).toHaveBeenCalledTimes(1);
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([0, 0, 0]);
    expect(screen.getByRole('alert')).toBeTruthy();
  });

  it('retains the admitted configuration and queue when a same-owner replacement is rejected', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    // Wait for the acknowledged configuration, not merely the dispatched call.
    await act(async () => undefined);
    host.deferApply = true;
    act(() => emit(config, 'first', { phase: 'begin' }));
    await act(async () => emit(config, 'first', { phase: 'release', position: [10, 20, 0] }));
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([10, 20, 0]),
    );
    host.configure.mockRejectedValueOnce(new Error('Rejected replacement'));
    // Make the current authored revision available for configuration.
    act(() => host.publish?.());
    fireEvent.click(screen.getByRole('button', { name: 'rotate' }));
    await waitFor(() =>
      expect(screen.getByRole('alert')).toHaveTextContent('Rejected replacement'),
    );
    expect(host.clear).not.toHaveBeenCalled();
    // Native can still emit a gesture using the previous admitted registration.
    act(() => emit(config, 'second', { phase: 'begin', nodePath: ['sprite'] }));
    await act(async () => emit(config, 'second', { phase: 'release', position: [30, 40, 0] }));
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([30, 40, 0]),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
  });

  it('keeps the gesture and final sample through delayed focused publication', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    host.configure.mockClear();
    host.finish.mockClear();
    act(() => emit(config, 'delayed', { phase: 'begin' }));
    for (const x of [10, 20, 30]) {
      act(() => emit(config, 'delayed', { phase: 'update', position: [x, 40, 0] }));
      expect(screen.getByLabelText('Position X')).toHaveValue(String(x));
      expect(screen.getByLabelText('Position Y')).toHaveValue('40');
      expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
      expect(host.configure).not.toHaveBeenCalled();
      expect(host.finish).not.toHaveBeenCalled();
    }
    host.deferApply = true;
    await act(async () => emit(config, 'delayed', { phase: 'release', position: [30, 40, 0] }));
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([30, 40, 0]),
    );
    expect(window.noveltea.nativeProjectPatch).toHaveBeenCalledTimes(1);
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    expect(host.finish).not.toHaveBeenCalled();
    expect(host.configure).not.toHaveBeenCalled();
    act(() => host.publish?.());
    expect(host.finish).not.toHaveBeenCalled();
    expect(host.configure).not.toHaveBeenCalled();
    expect(host.configure).not.toHaveBeenCalledWith(null);
  });

  it('retires a released sample when replacement fails and restores editability', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    const config = await editConfiguration();
    host.deferApply = true;
    act(() => emit(config, 'failed', { phase: 'begin' }));
    await act(async () => emit(config, 'failed', { phase: 'release', position: [30, 40, 0] }));
    expect(host.finish).not.toHaveBeenCalled();
    act(() => host.fail?.('Preview build failed'));
    expect(host.clear).toHaveBeenCalledWith(config.configurationId);
    expect(screen.getByRole('alert')).toHaveTextContent('Preview build failed');
    act(() => host.publish?.());
    expect((await editConfiguration()).configurationId).toBe(config.configurationId);
  });

  it('updates native snap settings without opening the popover or editing Project history', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    await editConfiguration();
    fireEvent.click(screen.getByRole('button', { name: 'Snap' }));
    await waitFor(() =>
      expect(host.configure.mock.calls.at(-1)?.[0]?.snap).toEqual({
        enabled: true,
        moveStep: 8,
        rotateStepDeg: 15,
        scaleStep: 0.1,
      }),
    );
    expect(screen.queryByLabelText('Move snap step')).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Snap settings' }));
    fireEvent.change(await screen.findByLabelText('Move snap step'), { target: { value: '16' } });
    await waitFor(() => expect(host.configure.mock.calls.at(-1)?.[0]?.snap?.moveStep).toBe(16));
    fireEvent.change(screen.getByLabelText('Move snap step'), { target: { value: '-1' } });
    expect(host.configure.mock.calls.at(-1)?.[0]?.snap?.moveStep).toBe(16);
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
  });

  it.each(['canvas-2d', 'world-3d'] as const)(
    'preserves the appropriate group tool and restores Pivot in %s',
    async (space) => {
      const project = createAuthoringProject();
      project.stages.hall = {
        id: 'hall',
        label: 'Hall',
        data: {
          kind: 'stage',
          space,
          nodes: [{ id: 'sprite' }, { id: 'other' }],
        },
      };
      admitNativeRendererCommandFixture(project);
      render(<StageEditor tab={tab} />);
      fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
      await editConfiguration();
      for (const tool of ['rotate', 'scale', space === 'canvas-2d' ? 'Pivot Edit' : 'pivot']) {
        fireEvent.click(screen.getByRole('button', { name: tool }));
        expect(screen.getByRole('button', { name: tool }).getAttribute('aria-pressed')).toBe(
          'true',
        );
        fireEvent.click(screen.getByRole('button', { name: 'other' }), { shiftKey: true });
        if (space === 'world-3d' && tool !== 'pivot') {
          expect(screen.getByRole('button', { name: tool })).toHaveAttribute(
            'aria-pressed',
            'true',
          );
          expect(screen.getByRole('button', { name: tool })).toBeEnabled();
          expect(screen.getByLabelText('Manipulation orientation')).toBeEnabled();
        } else {
          expect(screen.getByRole('button', { name: 'move' })).toHaveAttribute(
            'aria-pressed',
            'true',
          );
          expect(screen.getByRole('button', { name: tool })).toBeDisabled();
          if (space === 'canvas-2d')
            expect(screen.getByLabelText('Manipulation orientation')).toBeDisabled();
        }
        if (space === 'canvas-2d' && tool === 'rotate') {
          act(() => {
            window.dispatchEvent(
              new CustomEvent('noveltea:stage-tool', { detail: { tabId: tab.id, tool: 'scale' } }),
            );
          });
        }
        fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
        expect(screen.getByRole('button', { name: tool }).getAttribute('aria-pressed')).toBe(
          'true',
        );
      }
      expect(useCommandStore.getState().history.entries).toHaveLength(0);
    },
  );

  it('commits rotation and scale as independent undoable local transform changes', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    fireEvent.click(screen.getByRole('button', { name: 'rotate' }));
    await waitFor(() => expect(host.configure.mock.calls.at(-1)?.[0]?.tool).toBe('rotate'));
    const rotation = await editConfiguration();
    act(() => emit(rotation, 'rotate', { phase: 'begin' }));
    await act(async () =>
      emit(rotation, 'rotate', { phase: 'release', transform: { rotationDeg: [0, 0, 45] } }),
    );
    const transform = '/stages/hall/data/nodes/0/transform';
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual({
        position: [0, 0, 0],
        rotationDeg: [0, 0, 45],
      }),
    );
    fireEvent.click(screen.getByRole('button', { name: 'scale' }));
    await waitFor(() => expect(host.configure.mock.calls.at(-1)?.[0]?.tool).toBe('scale'));
    const scale = await editConfiguration();
    act(() => emit(scale, 'scale', { phase: 'begin' }));
    await act(async () =>
      emit(scale, 'scale', { phase: 'release', transform: { scale: [2, 3, 1] } }),
    );
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual({
        position: [0, 0, 0],
        rotationDeg: [0, 0, 45],
        scale: [2, 3, 1],
      }),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual({
      position: [0, 0, 0],
      rotationDeg: [0, 0, 45],
    });
  });

  it('streams rAF-coalesced transient patches while scrubbing VRM expression and morph sliders with one Undo entry on release', async () => {
    const project = createAuthoringProject({ id: 'native-command', name: 'VRM scrub fixture' });
    project.assets.hero = {
      id: 'hero',
      label: 'Hero VRM',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/hero.vrm' },
        aliases: [],
        imageMetadata: null,
        modelBindings: [{ kind: 'morph', bindingKey: 'smile', target: { name: 'Smile' } }],
      },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [
          {
            id: 'avatar',
            model: {
              asset: { $ref: { collection: 'assets', id: 'hero' } },
              morphWeights: { smile: 0.2 },
              expressionWeights: { happy: 0.25 },
            },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    let rejectNextInspect = false;
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      writable: true,
      value: vi.fn(async () =>
        rejectNextInspect
          ? { ok: false, diagnostics: [{ code: 'model.stale', message: 'Revision changed' }] }
          : {
              ok: true,
              diagnostics: [],
              model: {
                sourceRevision: 'sha256:' + 'a'.repeat(64),
                animationOnly: false,
                defaultScene: 0,
                scenes: [{ name: 'Main', roots: [0] }],
                nodes: [
                  {
                    name: 'Head',
                    children: [],
                    mesh: 0,
                    textureMaterials: [],
                    camera: null,
                    decomposable: true,
                  },
                ],
                meshes: [
                  {
                    morphTargets: [{ name: 'Smile', defaultWeight: 0, sparseDeltaCount: 3 }],
                  },
                ],
                skins: [],
                clips: [],
                cameras: [],
                materials: [],
                images: [],
                dependencies: [],
                bindings: [],
                meta: {
                  name: 'Hero',
                  version: '1',
                  authors: [],
                  licenseUrl: 'https://example.com',
                },
                humanoid: { bones: { head: 0 }, restHipsHeight: 1 },
                expressions: [
                  {
                    name: 'happy',
                    isBinary: false,
                    morphBindCount: 1,
                    colorBindCount: 0,
                    textureBindCount: 0,
                  },
                ],
              },
            },
      ),
    });
    try {
      render(<StageEditor tab={tab} />);
      fireEvent.click(screen.getByRole('button', { name: 'avatar' }));
      const read = () =>
        useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!.model!;

      const happySlider = (await screen.findByLabelText('happy')) as HTMLInputElement;
      await waitFor(() => expect(happySlider).toBeEnabled());
      expect(happySlider.type).toBe('range');

      // Drag expression slider: transient patch streams with 0 CommandBus dispatches.
      const historyBefore = useCommandStore.getState().history.entries.length;
      fireEvent.pointerDown(happySlider);
      fireEvent.change(happySlider, { target: { value: '0.4' } });
      fireEvent.change(happySlider, { target: { value: '0.75' } });
      await waitFor(() => expect(host.transientPatch).toHaveBeenCalled());
      expect(host.transientPatch.mock.lastCall?.[0]).toMatchObject({
        recordId: 'hall',
        nodePath: ['avatar'],
        ops: [{ op: 'add', path: '/model/expressionWeights', value: { happy: 0.75 } }],
      });
      expect(read().expressionWeights).toEqual({ happy: 0.25 });
      expect(useCommandStore.getState().history.entries).toHaveLength(historyBefore);
      expect(host.transientClear).not.toHaveBeenCalled();

      // Release commits once without sending an eager pre-commit clear.
      host.deferApply = true;
      fireEvent.pointerUp(happySlider);
      await waitFor(() => expect(read().expressionWeights).toEqual({ happy: 0.75 }));
      expect(useCommandStore.getState().history.entries).toHaveLength(historyBefore + 1);
      expect(host.transientClear).not.toHaveBeenCalled();
      host.deferApply = false;
      act(() => host.publish?.());
      expect(host.transientClear).not.toHaveBeenCalled();

      await act(async () => {
        expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      });
      expect(read().expressionWeights).toEqual({ happy: 0.25 });
      await act(async () => {
        expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
      });
      expect(read().expressionWeights).toEqual({ happy: 0.75 });

      // Escape mid-drag on morph slider reverts with 0 Undo entries and clears WASM transient patch.
      const smileSlider = screen.getByLabelText('smile') as HTMLInputElement;
      expect(smileSlider.type).toBe('range');
      host.transientPatch.mockClear();
      fireEvent.pointerDown(smileSlider);
      fireEvent.change(smileSlider, { target: { value: '0.9' } });
      await waitFor(() => expect(host.transientPatch).toHaveBeenCalled());
      expect(host.transientPatch.mock.lastCall?.[0]).toMatchObject({
        nodePath: ['avatar'],
        ops: [{ op: 'add', path: '/model/morphWeights', value: { smile: 0.9 } }],
      });
      fireEvent.keyDown(smileSlider, { key: 'Escape' });
      expect(smileSlider.value).toBe('0.2');
      expect(read().morphWeights).toEqual({ smile: 0.2 });
      expect(useCommandStore.getState().history.entries).toHaveLength(historyBefore + 1);
      expect(host.transientClear).toHaveBeenCalledTimes(1);

      // Rejected commit on release clears the transient patch in WASM.
      host.transientPatch.mockClear();
      host.transientClear.mockClear();
      rejectNextInspect = true;
      fireEvent.pointerDown(smileSlider);
      fireEvent.change(smileSlider, { target: { value: '0.6' } });
      await waitFor(() => expect(host.transientPatch).toHaveBeenCalled());
      fireEvent.pointerUp(smileSlider);
      await waitFor(() => expect(host.transientClear).toHaveBeenCalledTimes(1));
      expect(read().morphWeights).toEqual({ smile: 0.2 });
    } finally {
      Reflect.deleteProperty(window.noveltea, 'nativeProjectInspectModelAsset');
    }
  });

  it('organizes StageModelInspector into collapsible subsections, commits Shadows toggles, and auto-expands overrides on Alt+click node drilling', async () => {
    const project = createAuthoringProject({ id: 'native-command', name: 'Model subsections' });
    project.assets.hero = {
      id: 'hero',
      label: 'Hero VRM',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/hero.vrm' },
        aliases: [],
        imageMetadata: null,
      },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [
          {
            id: 'avatar',
            model: { asset: { $ref: { collection: 'assets', id: 'hero' } } },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      writable: true,
      value: vi.fn(async () => ({
        ok: true,
        diagnostics: [],
        model: {
          sourceRevision: 'sha256:' + 'a'.repeat(64),
          animationOnly: false,
          defaultScene: 0,
          scenes: [{ name: 'Main', roots: [0] }],
          nodes: [
            {
              name: 'Head',
              children: [],
              mesh: 0,
              textureMaterials: [],
              camera: null,
              decomposable: true,
            },
          ],
          meshes: [{ morphTargets: [] }],
          skins: [],
          clips: [],
          cameras: [],
          materials: [],
          images: [],
          dependencies: [],
          bindings: [],
          meta: { name: 'Hero', version: '1', authors: [], licenseUrl: 'https://example.com' },
          humanoid: { bones: { head: 0 }, restHipsHeight: 1 },
          expressions: [],
        },
      })),
    });
    try {
      render(<StageEditor tab={tab} />);
      fireEvent.click(screen.getByRole('button', { name: 'avatar' }));
      const read = () =>
        useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!.model!;

      const assetSection = await screen.findByRole('button', { name: /^Asset & Scene$/ });
      expect(screen.queryByRole('button', { name: /^Expressions & Morphs/ })).toBeNull();
      expect(screen.queryByRole('button', { name: /^Clips & Audition/ })).toBeNull();
      expect(screen.getByText('Whole scene')).toBeVisible();
      expect(screen.getByRole('combobox', { name: 'Add root node' })).toBeEnabled();
      const humanoidSection = screen.getByRole('button', {
        name: /^Humanoid \(Gaze \/ IK \/ Spring\)/,
      });
      const overridesSection = screen.getByRole('button', {
        name: /^Materials & Node Overrides/,
      });
      const shadowsSection = screen.getByRole('button', { name: /^Shadows$/ });

      // Everyday sections open by default; heavy override/advanced sections collapsed by default.
      expect(assetSection).toHaveAttribute('aria-expanded', 'true');
      expect(humanoidSection).toHaveAttribute('aria-expanded', 'false');
      expect(overridesSection).toHaveAttribute('aria-expanded', 'false');
      expect(shadowsSection).toHaveAttribute('aria-expanded', 'false');

      // Alt+click model-node drilling auto-expands Materials & Node Overrides.
      await waitFor(() =>
        expect(host.configure.mock.calls.at(-1)?.[0]?.nodePath).toEqual(['avatar']),
      );
      const cfg = host.configure.mock.calls.at(-1)![0]!;
      act(() => {
        dispatchStageViewportEvent(cfg.routeId, {
          version: 1,
          type: 'stage-viewport-selection',
          routeId: cfg.routeId,
          configurationId: cfg.configurationId,
          selectionPath: ['avatar'],
          modelNode: 0,
        });
      });
      await waitFor(() => expect(overridesSection).toHaveAttribute('aria-expanded', 'true'));
      expect(screen.getByRole('combobox', { name: 'Model Node' })).toHaveTextContent('Head');

      // Expanding Shadows exposes Cast/Receive shadows switches backed by native Undo/Redo.
      fireEvent.click(shadowsSection);
      expect(shadowsSection).toHaveAttribute('aria-expanded', 'true');
      fireEvent.click(screen.getByRole('switch', { name: 'Cast shadows' }));
      await waitFor(() => expect(read().castShadows).toBe(false));
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
      expect(read().castShadows).toBeUndefined();
    } finally {
      Reflect.deleteProperty(window.noveltea, 'nativeProjectInspectModelAsset');
    }
  });
});
