import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { subscribeStageViewportEvents } from '@/preview/stage-viewport-events';
import {
  beginStageViewportDrag,
  type StageViewportDrag,
} from '@/preview/stage-viewport-transaction';
import { useCommandStore } from '@/commands/command-store';
import { measureProjectEdit } from '@/commands/project-edit-timings';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import type { StageViewportEditConfig, ViewportTransform } from '../../../shared/preview-protocol';
import { useProjectStore } from '@/project/project-store';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';
import { SpatialNodeActions } from './SpatialNodeActions';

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
  const [selectedKey, setSelectedKey] = useState<string>();
  // Only an explicit selection change reconfigures a live viewport. A native
  // pointer-down can select its picked node and begin a gesture atomically.
  const selectedKeyRef = useRef<string | undefined>(undefined);
  const [selectionEpoch, setSelectionEpoch] = useState(0);
  const selectNode = useCallback((key: string | undefined, reconfigure = true) => {
    if (selectedKeyRef.current === key) return;
    selectedKeyRef.current = key;
    setSelectedKey(key);
    if (reconfigure) setSelectionEpoch((value) => value + 1);
  }, []);
  const [edit, setEdit] = useState(false);
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [proof, setProof] = useState<{
    result: AppliedPreviewDocumentResult;
    projectRevision: number;
  } | null>(null);
  const [readout, setReadout] = useState<ViewportTransform | null>(null);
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
  // A released gesture remains visible while the native command and the
  // asynchronous focused-document replacement complete. The next applied
  // configuration (or explicit cancellation) retires it, not the command ACK.
  const released = useRef<{
    lease: PreviewHostLease;
    projectInstanceId: string;
    stageId: string;
    projectRevision: number;
    configurationId: string;
    dragId: string;
    workingRevision: number;
    accepted: boolean;
  } | null>(null);
  const retiredOverlayIds = useCallback(
    (nextWorkingRevision: number) => {
      const pending = released.current;
      return pending?.accepted &&
        pending.projectInstanceId === projectInstanceId &&
        pending.stageId === stageId &&
        pending.lease === lease &&
        pending.projectRevision + 1 === projectRevision &&
        pending.workingRevision + 1 === nextWorkingRevision
        ? [pending.dragId]
        : [];
    },
    [lease, projectInstanceId, projectRevision, stageId],
  );
  const [releaseEpoch, setReleaseEpoch] = useState(0);
  const retireReleased = useCallback((reconfigure = true, retainPendingInput = false) => {
    const pending = released.current;
    released.current = null;
    if (pending) {
      void pending.lease
        .send((controller) =>
          controller.finishStageViewportDrag(
            pending.configurationId,
            pending.dragId,
            retainPendingInput,
          ),
        )
        .catch(() => undefined);
      if (reconfigure) setReleaseEpoch((value) => value + 1);
    }
    setReadout(null);
  }, []);
  useEffect(
    () => () => {
      retireReleased(false);
      if (lease)
        void lease
          .send((controller) => controller.setStageViewportEdit(null))
          .catch(() => undefined);
    },
    [lease, retireReleased],
  );
  const handlePreviewFailure = useCallback(
    (message: string) => {
      retireReleased();
      setError(message);
    },
    [retireReleased],
  );
  const handleApplied = useCallback(
    (result: AppliedPreviewDocumentResult) => {
      if (result.disposition === 'superseded') return;
      setProof((previous) =>
        previous?.projectRevision === projectRevision &&
        previous.result.revision === result.revision &&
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
  const layersRef = useRef(layers);
  layersRef.current = layers;
  useEffect(() => {
    if (!lease) return;
    const pending = released.current;
    if (
      pending &&
      (!edit ||
        pending.lease !== lease ||
        pending.projectInstanceId !== projectInstanceId ||
        pending.stageId !== stageId)
    )
      retireReleased(false);
    if (
      !edit ||
      !proof ||
      proof.projectRevision !== projectRevision ||
      proof.result.projectInstanceId !== projectInstanceId ||
      workingRevision === null ||
      proof.result.recordId !== stageId ||
      proof.result.kind !== 'stage-preview'
    ) {
      // A transiently stale proof is not a switch to Preview mode. Keep the
      // native workspace camera while waiting for the fresh focused result.
      if (!edit && !released.current)
        void lease
          .send((controller) => controller.setStageViewportEdit(null))
          .catch(() => undefined);
      return;
    }
    // Unrelated renders, command-store updates, and the old proof must not
    // reconfigure the native overlay while an acknowledged drag is pending.
    let resumePendingInput = false;
    if (released.current) {
      if (proof.projectRevision === released.current.projectRevision) return;
      resumePendingInput =
        released.current.accepted && proof.projectRevision === released.current.projectRevision + 1;
      // Native document publication already invalidated the old generation.
      retireReleased(false, resumePendingInput);
    }
    const configuredSelection = layersRef.current.find(
      (layer) => layer.key === selectedKeyRef.current,
    );
    const configuration: StageViewportEditConfig = {
      configurationId: crypto.randomUUID(),
      routeId: lease.leaseId,
      projectInstanceId,
      recordId: stageId,
      revision: proof.result.revision,
      tool,
      axis,
      selectionPath: configuredSelection ? (JSON.parse(configuredSelection.key) as string[]) : [],
      nodePath:
        configuredSelection && !configuredSelection.compositionId
          ? (JSON.parse(configuredSelection.key) as string[])
          : [],
    };
    let active: { id: string; transaction: StageViewportDrag } | null = null;
    let disposed = false;
    const finish = (id: string) => {
      void lease
        .send((controller) => controller.finishStageViewportDrag(configuration.configurationId, id))
        .catch(() => undefined);
    };
    const unsubscribe = subscribeStageViewportEvents(lease.leaseId, (event) => {
      if (disposed || event.configurationId !== configuration.configurationId || released.current)
        return;
      if (event.type === 'stage-viewport-selection') {
        if (active) return;
        const key = JSON.stringify(event.selectionPath);
        selectNode(
          event.selectionPath.length && layersRef.current.some((layer) => layer.key === key)
            ? key
            : undefined,
        );
        return;
      }
      if (event.phase === 'begin') {
        if (
          active ||
          useProjectStore.getState().projectRevision !== projectRevision ||
          useCommandStore.getState().nativeWorkingRevision !== workingRevision
        ) {
          finish(event.dragId);
          return;
        }
        const nodePath = event.nodePath ?? configuration.nodePath;
        const key = JSON.stringify(nodePath);
        const target = layersRef.current.find((layer) => layer.key === key && !layer.compositionId);
        if (!target) {
          finish(event.dragId);
          return;
        }
        const transaction = beginStageViewportDrag(stageId, nodePath, () => {
          active = null;
          setReadout(null);
          finish(event.dragId);
        });
        if (!transaction) {
          finish(event.dragId);
          return;
        }
        setError(null);
        selectNode(key, false);
        active = { id: event.dragId, transaction };
      } else if (active?.id === event.dragId) {
        if (event.phase === 'cancel') {
          active.transaction.cancel();
          active = null;
          setReadout(null);
        } else if (event.phase === 'update') {
          setReadout(event.transform ?? { position: event.position! });
        } else if (event.phase === 'release') {
          const transaction = active.transaction;
          const transform = event.transform ?? { position: event.position! };
          const pendingRelease = {
            lease,
            projectInstanceId,
            stageId,
            projectRevision,
            configurationId: configuration.configurationId,
            dragId: event.dragId,
            workingRevision: transaction.workingRevision,
            accepted: false,
          };
          released.current = pendingRelease;
          setReadout(transform);
          const releasedAt = performance.now();
          void transaction
            .commit(transform)
            .then((result) => {
              measureProjectEdit('stage-release-to-ack', releasedAt, {
                path: `/stages/${stageId}`,
                sequence: projectRevision,
                ok: result.ok,
              });
              pendingRelease.accepted = result.ok && result.projectChanged;
              if (released.current === pendingRelease && (!result.ok || !result.projectChanged)) {
                retireReleased();
                if (!result.ok) setError(result.diagnostics[0]?.message ?? 'Stage move rejected.');
              }
            })
            .catch((reason: unknown) => {
              if (released.current === pendingRelease) {
                retireReleased();
                setError(reason instanceof Error ? reason.message : 'Stage transform rejected.');
              }
            })
            .finally(() => {
              active = null;
            });
          return true;
        }
      }
    });
    void lease
      .send((controller) => controller.setStageViewportEdit(configuration, resumePendingInput))
      .catch((reason: unknown) => {
        if (!disposed)
          setError(reason instanceof Error ? reason.message : 'Stage Edit unavailable.');
      });
    return () => {
      disposed = true;
      unsubscribe();
      if (released.current?.configurationId !== configuration.configurationId)
        active?.transaction.cancel();
      active = null;
      if (released.current?.configurationId !== configuration.configurationId) {
        setReadout(null);
      }
    };
  }, [
    edit,
    lease,
    proof,
    projectInstanceId,
    projectRevision,
    selectionEpoch,
    selectNode,
    stageId,
    workingRevision,
    tool,
    axis,
    retireReleased,
    releaseEpoch,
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
                title="Reset workspace camera"
                onClick={() => {
                  if (lease)
                    void lease
                      .send((controller) => controller.resetStageWorkspaceCamera())
                      .catch(() => undefined);
                }}
              >
                Reset view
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
              aria-pressed={layer.key === selectedKey}
              className="block w-full truncate rounded py-1 text-left text-xs hover:bg-muted aria-pressed:bg-accent"
              style={{ paddingLeft: `${4 + layer.depth * 12}px` }}
              onClick={() => selectNode(layer.key)}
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
            retiredOverlayIds={retiredOverlayIds}
            onFocusedDocumentFailure={handlePreviewFailure}
          />
          {edit && (
            <div className="px-2 py-1 text-xs text-muted-foreground">
              G / R / T: tools · Middle-drag: pan · Wheel: zoom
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
              </dl>
            </>
          ) : (
            <p className="text-muted-foreground">Select a node in Layers.</p>
          )}
        </aside>
      </div>
    </div>
  );
}
