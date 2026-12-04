import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { subscribeStageViewportEvents } from '@/preview/stage-viewport-events';
import {
  StageViewportTransactionQueue,
  type StageViewportDrag,
} from '@/preview/stage-viewport-transaction';
import { useCommandStore } from '@/commands/command-store';
import { measureProjectEdit } from '@/commands/project-edit-timings';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import type {
  StageViewportEditConfig,
  ViewportBounds,
  ViewportTransform,
} from '../../../shared/preview-protocol';
import { useProjectStore } from '@/project/project-store';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { SpatialNodeActions } from './SpatialNodeActions';
import { commitCanvasDrop, commitMountedCompositionInput } from './spatial-record-editing';
import { CompositionInputControl, type CompositionValue } from './CompositionInputControl';
import { FocusedPreviewPlayhead } from './FocusedPreviewPlayhead';

interface Layer {
  key: string;
  node: StageNodeData;
  depth: number;
  compositionId?: string;
}

export function StageEditor({ tab }: WorkbenchEditorProps) {
  const project = useProjectStore((state) => state.admittedProject);
  const stageId = tab.resource?.entityId ?? '';
  const stage = project?.stages[stageId];
  const [selectedKeys, setSelectedKeys] = useState<string[]>([]);
  const selectedKey = selectedKeys.at(-1);
  // Only an explicit selection change reconfigures a live viewport. A native
  // pointer-down can select its picked node and begin a gesture atomically.
  const selectedKeysRef = useRef<string[]>([]);
  const [selectionEpoch, setSelectionEpoch] = useState(0);
  const selectNodes = useCallback((keys: string[], reconfigure = true) => {
    if (JSON.stringify(selectedKeysRef.current) === JSON.stringify(keys)) return;
    selectedKeysRef.current = keys;
    setSelectedKeys(keys);
    if (reconfigure) setSelectionEpoch((value) => value + 1);
  }, []);
  const selectNode = useCallback(
    (key: string | undefined) => selectNodes(key ? [key] : []),
    [selectNodes],
  );
  const [edit, setEdit] = useState(true);
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [proof, setProof] = useState<{
    result: AppliedPreviewDocumentResult;
    projectRevision: number;
  } | null>(null);
  const [activeReadout, setActiveReadout] = useState<{
    key: string;
    transform?: ViewportTransform;
    bounds?: ViewportBounds;
  } | null>(null);
  const [, queueChanged] = useState(0);
  const [tool, setTool] = useState<NonNullable<StageViewportEditConfig['tool']>>('move');
  const [axis, setAxis] = useState<NonNullable<StageViewportEditConfig['axis']>>('free');
  useEffect(() => {
    if (!edit) return;
    const handle = (event: Event) => {
      const { tabId, tool: requested } = (event as CustomEvent<{ tabId: string; tool: unknown }>)
        .detail;
      if (
        tabId !== tab.id ||
        (requested !== 'move' && requested !== 'rotate' && requested !== 'scale')
      )
        return;
      setTool(requested);
      setAxis('free');
    };
    window.addEventListener('noveltea:stage-tool', handle);
    return () => window.removeEventListener('noveltea:stage-tool', handle);
  }, [edit, tab.id]);
  const [error, setError] = useState<string | null>(null);
  const projectRevision = useProjectStore((state) => state.projectRevision);
  const projectInstanceId = useProjectStore((state) => state.projectInstanceId);
  const workingRevision = useCommandStore((state) => state.nativeWorkingRevision);
  const queueRef = useRef<StageViewportTransactionQueue | null>(null);
  const configRef = useRef<StageViewportEditConfig | null>(null);
  const admittedConfigRef = useRef<{
    configuration: StageViewportEditConfig;
    selectionEpoch: number;
    sequence: number;
  } | null>(null);
  const configSequence = useRef(0);
  const configuredSelectionEpoch = useRef(-1);
  const proofRef = useRef(proof);
  proofRef.current = proof;
  const prepareOverlayRetirement = useCallback((nextWorkingRevision: number) => {
    const queue = queueRef.current;
    if (!queue) return;
    const ids = queue.retiredOverlayIds(nextWorkingRevision);
    return { ids, acknowledge: () => queue.retireIds(ids) };
  }, []);
  const handlePreviewFailure = useCallback((message: string) => {
    queueRef.current?.clear(message);
    setError(message);
  }, []);
  const handleApplied = useCallback(
    (result: AppliedPreviewDocumentResult) => {
      if (result.disposition === 'superseded') return;
      setProof((previous) =>
        previous?.projectRevision === projectRevision &&
        previous.result.revision === result.revision &&
        previous.result.sampleGeneration === result.sampleGeneration &&
        previous.result.projectInstanceId === result.projectInstanceId
          ? previous
          : { result, projectRevision },
      );
    },
    [projectRevision],
  );
  const root = useMemo(() => ({ kind: 'stage-preview' as const, recordId: stageId }), [stageId]);
  const inputs = useMemo(() => ({ sampleTimeMs: null }), []);
  const layers = useMemo(() => {
    const result: Layer[] = [];
    function visit(nodes: StageNodeData[], path: string[], depth: number, stack: string[]) {
      for (const node of nodes) {
        const nextPath = [...path, node.id];
        result.push({ key: JSON.stringify(nextPath), node, depth, compositionId: stack.at(-1) });
        visit(node.children ?? [], nextPath, depth + 1, stack);
        const compositionId = node.composition?.$ref.id;
        if (!compositionId || stack.includes(compositionId)) continue;
        const composition = project?.compositions[compositionId];
        if (composition)
          visit(composition.data.nodes, [...nextPath, 'composition:'], depth + 1, [
            ...stack,
            compositionId,
          ]);
      }
    }
    visit(stage?.data.nodes ?? [], [], 0, []);
    return result;
  }, [project, stage]);
  const selection = layers.find((layer) => layer.key === selectedKey);
  const mountedComposition =
    selection &&
    !selection.compositionId &&
    selection.node.composition &&
    project?.compositions[selection.node.composition.$ref.id];
  const setMountedInput = (name: string, value: CompositionValue | undefined) => {
    if (!selection || selection.compositionId || !edit) return;
    void commitMountedCompositionInput(
      stageId,
      JSON.parse(selection.key) as string[],
      name,
      value,
    ).catch((reason: unknown) =>
      setError(reason instanceof Error ? reason.message : String(reason)),
    );
  };
  const layersRef = useRef(layers);
  layersRef.current = layers;
  const readout = selectedKey
    ? {
        ...queueRef.current?.readout(JSON.parse(selectedKey) as string[]),
        ...(activeReadout?.key === selectedKey ? activeReadout.transform : undefined),
      }
    : null;
  const boundsReadout = selectedKey
    ? ((activeReadout?.key === selectedKey ? activeReadout.bounds : undefined) ??
      queueRef.current?.boundsReadout(JSON.parse(selectedKey) as string[]) ??
      selection?.node.bounds)
    : undefined;
  useEffect(() => {
    if (!lease || !edit || !projectInstanceId) return;
    let active: { id: string; key: string; transaction: StageViewportDrag } | null = null;
    let disposed = false;
    const clearNative = () => {
      const configuration = configRef.current;
      if (!configuration) return;
      void lease
        .send((controller) => controller.clearStageViewportOverlays(configuration.configurationId))
        .catch(() => undefined);
    };
    const queue = new StageViewportTransactionQueue(
      stageId,
      () => {
        if (!disposed) queueChanged((value) => value + 1);
      },
      (reason) => {
        if (disposed) return;
        setActiveReadout(null);
        clearNative();
        if (reason) setError(reason);
      },
    );
    queueRef.current = queue;
    const finish = (configurationId: string, id: string) => {
      void lease
        .send((controller) => controller.finishStageViewportDrag(configurationId, id))
        .catch(() => undefined);
    };
    const unsubscribe = subscribeStageViewportEvents(lease.leaseId, (event) => {
      if (event.type === 'stage-viewport-hover') return;
      const configuration = configRef.current;
      if (disposed || !configuration || event.configurationId !== configuration.configurationId)
        return;
      if (event.type === 'stage-viewport-drop') {
        const proof = proofRef.current;
        if (
          active ||
          !proof ||
          proof.result.revision !== event.revision ||
          proof.projectRevision !== useProjectStore.getState().projectRevision
        ) {
          setError('Canvas drop preview was superseded.');
          return;
        }
        setError(null);
        void commitCanvasDrop(stageId, event.record, event.point, proof.projectRevision)
          .then(({ result, nodeId }) => {
            if (disposed) return;
            if (result.ok) selectNodes([JSON.stringify([nodeId])]);
            else setError(result.diagnostics[0]?.message ?? 'Canvas drop was rejected.');
          })
          .catch((reason: unknown) => {
            if (!disposed) setError(reason instanceof Error ? reason.message : String(reason));
          });
        return;
      }
      if (event.type === 'stage-viewport-selection') {
        if (active) return;
        const keys = (
          event.selectionPaths ?? (event.selectionPath.length ? [event.selectionPath] : [])
        )
          .map((path) => JSON.stringify(path))
          .filter((key) => layersRef.current.some((layer) => layer.key === key));
        selectNodes(keys, false);
        return;
      }
      if (event.phase === 'begin') {
        if (active || !queue.canBeginFromPreview(proofRef.current?.projectRevision)) {
          queue.clear('Stage viewport configuration was superseded.');
          clearNative();
          return;
        }
        const paths = event.nodePaths ?? [event.nodePath ?? configuration.nodePath];
        const nodePath = paths.at(-1)!;
        const key = JSON.stringify(nodePath);
        const target = layersRef.current.find((layer) => layer.key === key && !layer.compositionId);
        if (!target) {
          finish(configuration.configurationId, event.dragId);
          return;
        }
        const transaction = queue.begin(
          nodePath,
          event.dragId,
          () => {
            active = null;
            setActiveReadout(null);
            finish(configuration.configurationId, event.dragId);
          },
          event.intentKind ?? 'transform',
          paths,
        );
        if (!transaction) {
          finish(configuration.configurationId, event.dragId);
          return;
        }
        setError(null);
        selectNodes(
          paths.map((path) => JSON.stringify(path)),
          false,
        );
        active = { id: event.dragId, key, transaction };
      } else if (active?.id === event.dragId) {
        if (event.phase === 'cancel') {
          active.transaction.cancel();
          active = null;
          setActiveReadout(null);
        } else if (event.phase === 'update') {
          const key = active.key;
          if (event.intent?.kind === 'group') {
            setActiveReadout({
              key,
              transform: event.intent.transforms.find(
                (entry) => JSON.stringify(entry.nodePath) === key,
              )?.transform,
            });
          } else if (event.intent?.kind === 'bounds') {
            setActiveReadout({ key, bounds: event.intent.bounds });
          } else {
            setActiveReadout({ key, transform: event.transform ?? { position: event.position! } });
          }
        } else if (event.phase === 'release') {
          const transaction = active.transaction;
          const intent = event.intent ?? event.transform ?? { position: event.position! };
          active = null;
          setActiveReadout(null);
          const releasedAt = performance.now();
          void transaction
            .commit(intent)
            .then((result) => {
              measureProjectEdit('stage-release-to-ack', releasedAt, {
                path: `/stages/${stageId}`,
                sequence: transaction.projectRevision,
                ok: result.ok,
              });
            })
            .catch((reason: unknown) => {
              queue.clear(reason instanceof Error ? reason.message : 'Stage transform rejected.');
            });
          return true;
        }
      }
    });
    return () => {
      disposed = true;
      unsubscribe();
      queueRef.current = null;
      configRef.current = null;
      admittedConfigRef.current = null;
      queue.dispose();
      setActiveReadout(null);
      void lease.send((controller) => controller.setStageViewportEdit(null)).catch(() => undefined);
    };
  }, [edit, lease, projectInstanceId, selectNodes, stageId]);
  useEffect(() => {
    if (
      !edit ||
      !lease ||
      !proof ||
      proof.projectRevision !== projectRevision ||
      proof.result.projectInstanceId !== projectInstanceId ||
      workingRevision === null ||
      proof.result.recordId !== stageId ||
      proof.result.kind !== 'stage-preview'
    )
      return;
    const previous = configRef.current;
    if (
      previous &&
      previous.tool === tool &&
      previous.axis === axis &&
      previous.space === stage?.data.space &&
      configuredSelectionEpoch.current === selectionEpoch
    )
      return;
    const configuredSelection = layersRef.current.find(
      (layer) => layer.key === selectedKeysRef.current.at(-1),
    );
    const selectionPath = configuredSelection
      ? (JSON.parse(configuredSelection.key) as string[])
      : [];
    const configuration: StageViewportEditConfig = {
      configurationId: previous?.configurationId ?? crypto.randomUUID(),
      routeId: lease.leaseId,
      projectInstanceId,
      recordId: stageId,
      space: stage?.data.space,
      revision: proof.result.revision,
      tool,
      axis,
      selectionPath,
      ...(selectedKeysRef.current.length > 1
        ? {
            selectionPaths: selectedKeysRef.current
              .filter((key) => layersRef.current.some((layer) => layer.key === key))
              .map((key) => JSON.parse(key) as string[]),
          }
        : {}),
      nodePath: configuredSelection && !configuredSelection.compositionId ? selectionPath : [],
    };
    configRef.current = configuration;
    configuredSelectionEpoch.current = selectionEpoch;
    const queue = queueRef.current;
    const sequence = ++configSequence.current;
    void lease
      .send((controller) => controller.setStageViewportEdit(configuration))
      .then(() => {
        if (
          queueRef.current !== queue ||
          !queue ||
          sequence <= (admittedConfigRef.current?.sequence ?? 0)
        )
          return;
        admittedConfigRef.current = { configuration, selectionEpoch, sequence };
      })
      .catch((reason: unknown) => {
        if (configRef.current !== configuration) return;
        const admitted = admittedConfigRef.current;
        if (
          admitted &&
          admitted.configuration.configurationId === configuration.configurationId &&
          admitted.configuration.routeId === configuration.routeId &&
          admitted.configuration.projectInstanceId === configuration.projectInstanceId &&
          admitted.configuration.recordId === configuration.recordId
        ) {
          configRef.current = admitted.configuration;
          configuredSelectionEpoch.current = admitted.selectionEpoch;
        } else {
          configRef.current = null;
          configuredSelectionEpoch.current = -1;
          queueRef.current?.clear();
        }
        setError(reason instanceof Error ? reason.message : 'Stage Edit unavailable.');
      });
  }, [
    edit,
    lease,
    proof,
    projectInstanceId,
    projectRevision,
    selectionEpoch,
    stageId,
    stage?.data.space,
    workingRevision,
    tool,
    axis,
  ]);
  if (!stage) return <div className="p-4 text-sm text-muted-foreground">Stage not found.</div>;
  return (
    <div className="flex h-full min-h-0 flex-col">
      <header className="flex items-center justify-between border-b px-3 py-2 text-sm">
        <span className="font-medium">{stage.label}</span>
        <div className="flex items-center gap-2">
          <span className="text-xs text-muted-foreground">{stage.data.space}</span>
          {edit && (
            <>
              {(['move', 'rotate', 'scale'] as const).map((value) => (
                <button
                  key={value}
                  type="button"
                  aria-pressed={tool === value}
                  onClick={() => {
                    setTool(value);
                    setAxis('free');
                  }}
                  className="rounded px-2 py-1 capitalize aria-pressed:bg-accent"
                >
                  {value}
                </button>
              ))}
              <select
                aria-label="Manipulation axis"
                value={axis}
                onChange={(event) => setAxis(event.target.value as typeof axis)}
                className="rounded bg-background px-1 py-1"
              >
                <option value="free">{tool === 'rotate' ? 'Z' : 'Free'}</option>
                {(['x', 'y', 'z'] as const)
                  .filter(
                    (value) =>
                      stage.data.space === 'world-3d' ||
                      (tool === 'rotate' ? value === 'z' : value !== 'z'),
                  )
                  .map((value) => (
                    <option key={value} value={value}>
                      {value.toUpperCase()}
                    </option>
                  ))}
              </select>
              <button
                type="button"
                className="rounded px-2 py-1"
                title={
                  stage.data.space === 'canvas-2d'
                    ? 'Fit reference canvas'
                    : 'Reset workspace camera'
                }
                onClick={() => {
                  if (lease)
                    void lease
                      .send((controller) => controller.resetStageWorkspaceCamera())
                      .catch(() => undefined);
                }}
              >
                {stage.data.space === 'canvas-2d' ? 'Fit' : 'Reset view'}
              </button>
            </>
          )}
          <button
            type="button"
            aria-pressed={edit}
            onClick={() => setEdit(true)}
            className="rounded px-2 py-1 aria-pressed:bg-accent"
          >
            Edit
          </button>
          <button
            type="button"
            aria-pressed={!edit}
            onClick={() => setEdit(false)}
            className="rounded px-2 py-1 aria-pressed:bg-accent"
          >
            Preview
          </button>
        </div>
      </header>
      <div className="flex min-h-0 flex-1">
        <aside className="w-48 shrink-0 overflow-auto border-r p-2">
          <h2 className="mb-2 px-1 text-xs font-medium text-muted-foreground">Layers</h2>
          {edit && (
            <SpatialNodeActions
              collection="stages"
              recordId={stageId}
              nodes={stage.data.nodes}
              stage={stage.data}
              selection={
                selection && !selection.compositionId
                  ? (JSON.parse(selection.key) as string[])
                  : null
              }
              onSelection={(path) => selectNode(path ? JSON.stringify(path) : undefined)}
              onError={setError}
            />
          )}
          {layers.map((layer) => (
            <button
              key={layer.key}
              type="button"
              aria-pressed={selectedKeys.includes(layer.key)}
              className="block w-full truncate rounded py-1 text-left text-xs hover:bg-muted aria-pressed:bg-accent"
              style={{ paddingLeft: `${4 + layer.depth * 12}px` }}
              onClick={(event) =>
                event.shiftKey && stage.data.space === 'canvas-2d'
                  ? selectNodes(
                      selectedKeys.includes(layer.key)
                        ? selectedKeys.filter((key) => key !== layer.key)
                        : [...selectedKeys, layer.key],
                    )
                  : selectNode(layer.key)
              }
            >
              {layer.node.id}
              {layer.compositionId ? ' (read-only)' : ''}
            </button>
          ))}
        </aside>
        <main className="flex min-h-0 min-w-0 flex-1 flex-col">
          <DerivedPreviewPane
            ownerTabId={tab.id}
            previewMode="stage"
            className="min-h-0 flex-1 bg-zinc-950"
            root={root}
            inputs={inputs}
            onLease={setLease}
            onFocusedDocumentApplied={handleApplied}
            prepareOverlayRetirement={prepareOverlayRetirement}
            onFocusedDocumentFailure={handlePreviewFailure}
          />
          <FocusedPreviewPlayhead
            key={stageId}
            lease={lease}
            generation={
              proof?.result.sampleGeneration &&
              proof.projectRevision === projectRevision &&
              proof.result.projectInstanceId === projectInstanceId &&
              proof.result.recordId === stageId &&
              lease?.committedFocusedResult()?.sampleGeneration === proof.result.sampleGeneration
                ? proof.result.sampleGeneration
                : undefined
            }
            onError={setError}
          />
          {edit && (
            <div className="px-2 py-1 text-xs text-muted-foreground">
              G / R / T: tools · Middle-drag: pan · Wheel: zoom
              {stage.data.space === 'canvas-2d'
                ? ' · Shift: toggle selection · Drag empty space: marquee · Space+drag: pan'
                : ''}
              {stage.data.space === 'world-3d'
                ? ' · Right-drag: orbit · Shift+right-drag: look · WASD/QE: fly (viewport focused)'
                : ''}
            </div>
          )}
        </main>
        <aside className="w-56 shrink-0 overflow-auto border-l p-3 text-xs">
          <h2 className="mb-2 font-medium">Inspector</h2>
          {error && (
            <p role="alert" className="mb-2 text-destructive">
              {error}
            </p>
          )}
          {selection ? (
            <>
              <div className="mb-2 font-medium">{selection.node.id}</div>
              {selectedKeys.length > 1 && (
                <p className="mb-2 text-muted-foreground">{selectedKeys.length} nodes selected</p>
              )}
              {selection.compositionId && (
                <p className="mb-2 text-muted-foreground">
                  Composition: {selection.compositionId} (read-only)
                </p>
              )}
              <dl className="grid grid-cols-[auto_1fr] gap-2">
                <dt>Position</dt>
                <dd>
                  {(readout?.position ?? selection.node.transform?.position ?? [0, 0, 0])
                    .map((value) => Number(value.toFixed(3)))
                    .join(', ')}
                </dd>
                <dt>Rotation</dt>
                <dd>
                  {(readout?.rotationDeg ?? selection.node.transform?.rotationDeg ?? [0, 0, 0])
                    .map((value) => Number(value.toFixed(3)))
                    .join(', ')}
                </dd>
                <dt>Scale</dt>
                <dd>
                  {(readout?.scale ?? selection.node.transform?.scale ?? [1, 1, 1])
                    .map((value) => Number(value.toFixed(3)))
                    .join(', ')}
                </dd>
                {boundsReadout && (
                  <>
                    <dt>Bounds</dt>
                    <dd>
                      {[boundsReadout.x, boundsReadout.y, boundsReadout.width, boundsReadout.height]
                        .map((value) => Number(value.toFixed(3)))
                        .join(', ')}
                    </dd>
                  </>
                )}
              </dl>
              {mountedComposition && project && (
                <div className="mt-4 space-y-3">
                  <h3 className="font-medium">Composition inputs</h3>
                  {Object.entries(mountedComposition.data.inputs ?? {}).map(
                    ([name, declaration]) => (
                      <div key={name} className="space-y-1">
                        <CompositionInputControl
                          key={selection.key + name}
                          name={name}
                          declaration={declaration}
                          value={selection.node.inputs?.[name] ?? declaration.default}
                          project={project}
                          disabled={!edit}
                          onValue={(value) => setMountedInput(name, value)}
                        />
                        {Object.hasOwn(selection.node.inputs ?? {}, name) && (
                          <button
                            type="button"
                            disabled={!edit}
                            className="text-muted-foreground"
                            onClick={() => setMountedInput(name, undefined)}
                          >
                            Reset {declaration.label ?? name}
                          </button>
                        )}
                      </div>
                    ),
                  )}
                </div>
              )}
            </>
          ) : (
            <p className="text-muted-foreground">Select a node in Layers.</p>
          )}
        </aside>
      </div>
    </div>
  );
}
