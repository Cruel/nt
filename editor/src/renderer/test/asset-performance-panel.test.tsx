import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { AssetPerformancePanel } from '@/asset-profiler/AssetPerformancePanel';
import { useAssetProfilerStore } from '@/asset-profiler/asset-profiler-store';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import {
  createAuthoringProject,
  isAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { assetProfilerEntry, assetProfilerFullPayload } from './fixtures/asset-profiler';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { installNativeValidationFixture } from '../test-support/native-validation-fixture';
import type { NativeProjectValidationResponse } from '../../shared/editor-tooling';
import type { FlowPredictionToolingProjection } from '../../shared/flow-prediction-tooling';

function hallPrediction(): FlowPredictionToolingProjection {
  return {
    derived: true,
    readOnly: true,
    slices: [
      {
        index: 0,
        point: { kind: 'room-lifecycle', room: { kind: 'room', id: 'hall' }, stage: 'after-enter' },
        provenance: [],
        frontier: 'normal',
        opaque: true,
        derived: true,
        edges: [],
        dependencyGroups: [],
        dependencies: [],
      },
    ],
    supplementalHints: [],
  };
}

beforeEach(() => {
  useAssetProfilerStore.getState().resetForEditorReload();
  useProjectStore.getState().clearProject();
  useWorkbenchStore.getState().resetWorkbench();
});

describe('AssetPerformancePanel', () => {
  it('keeps live prediction independent of asynchronous revision-fenced native static prediction', async () => {
    const project = createAuthoringProject();
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    project.entrypoint = { kind: 'room', id: 'hall' };
    admitNativeRendererCommandFixture(project);
    let finish!: (reply: Partial<NativeProjectValidationResponse>) => void;
    const validate = vi.fn(
      (..._args: Parameters<typeof window.noveltea.nativeProjectValidate>) =>
        new Promise<Partial<NativeProjectValidationResponse>>((resolve) => {
          finish = resolve;
        }),
    );
    const priorValidate = window.noveltea.nativeProjectValidate;
    installNativeValidationFixture(validate);
    const payload = assetProfilerFullPayload({ latestSequence: '2' });
    payload.retainedChanges = [
      {
        kind: 'prefetch-generation-upsert',
        sequence: '2',
        timestampNs: '20',
        generation: {
          generation: '7',
          timestampNs: '20',
          presentationRevision: '3',
          expectedNextCount: '1',
          possibleNextCount: '0',
          horizonOutcome: 'useful-frontier-exhausted',
          predictionPlan: [
            {
              cacheKey: {
                stableIdentity: 'texture|project:/intro.png|0',
                sourceGeneration: '1',
              },
              prediction: 'expected-next',
              executionDistance: '2',
              executionOrder: '4',
              dependencyPriority: '0',
              estimatedCost: {
                sourceBytes: '10',
                preparedCpuBytes: '20',
                gpuBytes: '30',
                audioBytes: '0',
                temporaryBytes: '0',
              },
              costEstimate: 'metadata',
              provenance: [
                {
                  root: 'flow-execution',
                  room: null,
                  exit: null,
                  supplementalHintId: null,
                  reasonChain: ['scene:opening:entry', 'scene:opening:step:show-intro'],
                },
              ],
            },
          ],
          opaqueFrontiers: [],
          submittedEntries: [
            {
              cacheKey: {
                stableIdentity: 'texture|project:/intro.png|0',
                sourceGeneration: '1',
              },
              prediction: 'expected-next',
            },
          ],
          submissionFailures: [],
          usedCount: '0',
          lateCount: '0',
          unusedCount: '0',
        },
      },
    ];
    const generationChange = payload.retainedChanges[0]!;
    if (generationChange.kind !== 'prefetch-generation-upsert') throw new Error('fixture mismatch');
    payload.activePrefetchGeneration = generationChange.generation;
    useAssetProfilerStore.getState().applyPayload(payload);
    useAssetProfilerStore.getState().setSelectedView('prediction');

    render(<AssetPerformancePanel />);

    expect(
      screen.getByText('Prediction horizon: useful reachable frontier exhausted'),
    ).toBeInTheDocument();
    expect(screen.getByText('texture|project:/intro.png|0')).toBeInTheDocument();
    expect(screen.getByText('2')).toBeInTheDocument();
    expect(
      screen.getByText(
        'Automatic → Flow execution → scene:opening:entry → scene:opening:step:show-intro',
      ),
    ).toBeInTheDocument();

    try {
      await waitFor(() => expect(validate).toHaveBeenCalled());
      expect(screen.queryByText('room:hall:after-enter')).not.toBeInTheDocument();
      if (!validate.mock.calls.at(-1)?.[5]) {
        await act(async () => finish({}));
        await waitFor(() => expect(validate.mock.calls.at(-1)?.[5]).toBe(true));
      }
      await act(async () => {
        finish({ prediction: hallPrediction() });
      });
      expect(await screen.findByText('room:hall:after-enter')).toBeInTheDocument();
      expect(screen.getByText('texture|project:/intro.png|0')).toBeInTheDocument();
      act(() => useCommandStore.setState({ nativeWorkingRevision: null }));
      expect(screen.queryByText('room:hall:after-enter')).not.toBeInTheDocument();
      expect(screen.getByText('texture|project:/intro.png|0')).toBeInTheDocument();
    } finally {
      Object.defineProperty(window.noveltea, 'nativeProjectValidate', {
        configurable: true,
        writable: true,
        value: priorValidate,
      });
    }

    act(() => {
      useAssetProfilerStore.getState().applyPayload({
        ...payload,
        latestSequence: '3',
        activePrefetchGeneration: null,
        retainedChanges: [
          ...payload.retainedChanges,
          {
            kind: 'prefetch-generation-released',
            sequence: '3',
            timestampNs: '21',
            generation: '7',
          },
        ],
      });
    });
    expect(screen.queryByText('texture|project:/intro.png|0')).not.toBeInTheDocument();
    expect(
      screen.getByText('No live prediction generation has been published yet.'),
    ).toBeInTheDocument();
  });

  it('offers an explicit prefetch-hint action for a safely resolved opaque prediction miss', async () => {
    const project = createAuthoringProject();
    project.assets.dynamic = {
      id: 'dynamic',
      label: 'Dynamic image',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'dynamic.png' },
        aliases: [],
        sampling: 'linear',
        imageMetadata: { width: 64, height: 64, hasAlpha: false, orientation: 1 },
      },
    };
    const room = defaultRoomData('Hall');
    room.lifecycle.afterEnter.push({
      id: 'dynamic-lua',
      kind: 'run-lua',
      source: 'choose_dynamic()',
    });
    project.rooms.hall = { id: 'hall', label: 'Hall', data: room };
    project.entrypoint = { kind: 'room', id: 'hall' };
    admitNativeRendererCommandFixture(project);

    const priorValidate = window.noveltea.nativeProjectValidate;
    installNativeValidationFixture(async (...args) =>
      args[5] ? { prediction: hallPrediction() } : {},
    );

    const payload = assetProfilerFullPayload({ latestSequence: '1' });
    payload.retainedChanges = [
      {
        kind: 'opaque-prediction-miss',
        sequence: '1',
        timestampNs: '20',
        miss: {
          cacheKey: {
            stableIdentity: 'texture|project:/dynamic.png|0',
            sourceGeneration: '1',
          },
          requestId: '7',
          generation: '3',
          frontier: {
            root: 'flow-execution',
            room: 'hall',
            exit: 'north-exit',
            supplementalHintId: null,
            attachmentPoint: 'room:hall:after-enter',
            reasonChain: ['room:hall:after-enter'],
          },
        },
      },
    ];
    useAssetProfilerStore.getState().applyPayload(payload);
    useAssetProfilerStore.getState().setSelectedView('prediction');

    render(<AssetPerformancePanel />);

    expect(await screen.findByText('Opaque prediction misses')).toBeInTheDocument();
    expect(screen.getByText('dynamic')).toBeInTheDocument();
    expect(screen.getByText(/Automatic → flow-execution/)).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Add prefetch hint here' }));

    await waitFor(() =>
      expect(
        Object.values((useProjectStore.getState().document as typeof project).prefetchHints),
      ).toContainEqual(expect.objectContaining({ id: 'prefetch-hint' })),
    );
    const updated = useProjectStore.getState().document;
    expect(isAuthoringProject(updated)).toBe(true);
    if (!isAuthoringProject(updated)) return;
    expect(Object.values(updated.prefetchHints)).toContainEqual({
      id: 'prefetch-hint',
      target: { kind: 'asset', asset: { $ref: { collection: 'assets', id: 'dynamic' } } },
      attachment: {
        kind: 'point',
        point: {
          kind: 'room-lifecycle',
          room: { $ref: { collection: 'rooms', id: 'hall' } },
          stage: 'after-enter',
        },
      },
    });
    Object.defineProperty(window.noveltea, 'nativeProjectValidate', {
      configurable: true,
      writable: true,
      value: priorValidate,
    });
  });

  it('removes persisted author prefetch hints without editing derived prediction data', async () => {
    const project = createAuthoringProject();
    const room = defaultRoomData('Hall');
    project.rooms.hall = { id: 'hall', label: 'Hall', data: room };
    project.entrypoint = { kind: 'room', id: 'hall' };
    project.prefetchHints['author-hint'] = {
      id: 'author-hint',
      target: { kind: 'room', room: { $ref: { collection: 'rooms', id: 'hall' } } },
      attachment: {
        kind: 'room',
        room: { $ref: { collection: 'rooms', id: 'hall' } },
        scope: 'resident',
      },
    };
    admitNativeRendererCommandFixture(project);
    useAssetProfilerStore.getState().setSelectedView('prediction');

    render(<AssetPerformancePanel />);

    expect(screen.getByText(/author-hint/)).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Remove' }));

    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof project).prefetchHints['author-hint'],
      ).toBeUndefined(),
    );
    const updated = useProjectStore.getState().document;
    expect(isAuthoringProject(updated)).toBe(true);
    if (!isAuthoringProject(updated)) return;
    expect(updated.prefetchHints['author-hint']).toBeUndefined();
    expect('flowPrediction' in updated).toBe(false);
  });

  it('virtualizes large live asset inventories', () => {
    const offsetHeight = vi
      .spyOn(HTMLElement.prototype, 'offsetHeight', 'get')
      .mockReturnValue(400);
    const offsetWidth = vi.spyOn(HTMLElement.prototype, 'offsetWidth', 'get').mockReturnValue(920);
    const boundingRect = vi.spyOn(HTMLElement.prototype, 'getBoundingClientRect').mockReturnValue({
      x: 0,
      y: 0,
      top: 0,
      left: 0,
      right: 920,
      bottom: 36,
      width: 920,
      height: 36,
      toJSON: () => ({}),
    });
    try {
      const assets = Array.from({ length: 1_000 }, (_, index) =>
        assetProfilerEntry(`project:/asset-${index.toString().padStart(4, '0')}.png`),
      );
      useAssetProfilerStore.getState().applyPayload(assetProfilerFullPayload({ assets }));
      useAssetProfilerStore.getState().setSelectedView('assets');

      render(<AssetPerformancePanel />);

      expect(screen.getByText('project:/asset-0000.png')).toBeInTheDocument();
      expect(screen.queryByText('project:/asset-0999.png')).not.toBeInTheDocument();
      expect(screen.getAllByRole('button', { name: 'Expand asset details' }).length).toBeLessThan(
        100,
      );
    } finally {
      boundingRect.mockRestore();
      offsetWidth.mockRestore();
      offsetHeight.mockRestore();
    }
  });
});
