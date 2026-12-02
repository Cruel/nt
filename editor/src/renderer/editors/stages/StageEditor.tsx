import { useCallback, useEffect, useMemo, useState } from 'react';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { subscribeStageViewportEvents } from '@/preview/stage-viewport-events';
import {
  beginStageViewportDrag,
  type StageViewportDrag,
} from '@/preview/stage-viewport-transaction';
import { useCommandStore } from '@/commands/command-store';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import type { StageViewportEditConfig } from '../../../shared/preview-protocol';
import { useProjectStore } from '@/project/project-store';
import type { WorkbenchEditorProps } from '@/workbench/editor-registry';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';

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
  const [edit, setEdit] = useState(false);
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [proof, setProof] = useState<{
    result: AppliedPreviewDocumentResult;
    projectRevision: number;
  } | null>(null);
  const [readout, setReadout] = useState<[number, number, number] | null>(null);
  const [error, setError] = useState<string | null>(null);
  const projectRevision = useProjectStore((state) => state.projectRevision);
  const projectInstanceId = useProjectStore((state) => state.projectInstanceId);
  const workingRevision = useCommandStore((state) => state.nativeWorkingRevision);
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
          visit(composition.data.nodes, [...nextPath, `composition:${compositionId}`], depth + 1, [
            ...stack,
            compositionId,
          ]);
      }
    }
    visit(stage?.data.nodes ?? [], [], 0, []);
    return result;
  }, [project, stage]);
  const selection = layers.find((layer) => layer.key === selectedKey);
  useEffect(() => {
    if (!lease) return;
    if (
      !edit ||
      !proof ||
      proof.projectRevision !== projectRevision ||
      proof.result.projectInstanceId !== projectInstanceId ||
      workingRevision === null ||
      proof.result.recordId !== stageId ||
      proof.result.kind !== 'stage-preview'
    ) {
      void lease.send((controller) => controller.setStageViewportEdit(null)).catch(() => undefined);
      return;
    }
    const configuration: StageViewportEditConfig = {
      configurationId: crypto.randomUUID(),
      routeId: lease.leaseId,
      projectInstanceId,
      recordId: stageId,
      revision: proof.result.revision,
      nodePath:
        selection && !selection.compositionId ? (JSON.parse(selection.key) as string[]) : [],
    };
    let active: { id: string; transaction: StageViewportDrag } | null = null;
    let disposed = false;
    const finish = (id: string) => {
      void lease
        .send((controller) => controller.finishStageViewportDrag(configuration.configurationId, id))
        .catch(() => undefined);
    };
    const unsubscribe = subscribeStageViewportEvents(lease.leaseId, (event) => {
      if (disposed || event.configurationId !== configuration.configurationId) return;
      if (event.phase === 'begin') {
        if (
          active ||
          useProjectStore.getState().projectRevision !== projectRevision ||
          useCommandStore.getState().nativeWorkingRevision !== workingRevision
        ) {
          finish(event.dragId);
          return;
        }
        const transaction = beginStageViewportDrag(stageId, configuration.nodePath, () => {
          active = null;
          setReadout(null);
          finish(event.dragId);
        });
        if (!transaction) {
          finish(event.dragId);
          return;
        }
        setError(null);
        active = { id: event.dragId, transaction };
      } else if (active?.id === event.dragId) {
        if (event.phase === 'cancel') {
          active.transaction.cancel();
          active = null;
          setReadout(null);
        } else if (event.phase === 'update') {
          setReadout(event.position);
        } else if (event.phase === 'release') {
          const transaction = active.transaction;
          setReadout(event.position);
          void transaction
            .commit({ position: event.position })
            .then((result) => {
              if (!disposed) {
                if (!result.ok) setError(result.diagnostics[0]?.message ?? 'Stage move rejected.');
                setReadout(null);
              }
            })
            .finally(() => {
              active = null;
              finish(event.dragId);
            });
        }
      }
    });
    void lease
      .send((controller) => controller.setStageViewportEdit(configuration))
      .catch((reason: unknown) => {
        if (!disposed)
          setError(reason instanceof Error ? reason.message : 'Stage Edit unavailable.');
      });
    return () => {
      disposed = true;
      unsubscribe();
      active?.transaction.cancel();
      active = null;
      setReadout(null);
      void lease.send((controller) => controller.setStageViewportEdit(null)).catch(() => undefined);
    };
  }, [edit, lease, proof, projectInstanceId, projectRevision, selection, stageId, workingRevision]);
  if (!stage) return <div className="p-4 text-sm text-muted-foreground">Stage not found.</div>;
  return (
    <div className="flex h-full min-h-0 flex-col">
      <header className="flex items-center justify-between border-b px-3 py-2 text-sm">
        <span className="font-medium">{stage.label}</span>
        <div className="flex items-center gap-2">
          <span className="text-xs text-muted-foreground">{stage.data.space}</span>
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
          {layers.map((layer) => (
            <button
              key={layer.key}
              type="button"
              aria-pressed={layer.key === selectedKey}
              className="block w-full truncate rounded py-1 text-left text-xs hover:bg-muted aria-pressed:bg-accent"
              style={{ paddingLeft: `${4 + layer.depth * 12}px` }}
              onClick={() => setSelectedKey(layer.key)}
            >
              {layer.node.id}
              {layer.compositionId ? ' (read-only)' : ''}
            </button>
          ))}
        </aside>
        <main className="min-w-0 flex-1">
          <DerivedPreviewPane
            ownerTabId={tab.id}
            previewMode="stage"
            root={root}
            inputs={inputs}
            onLease={setLease}
            onFocusedDocumentApplied={handleApplied}
          />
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
                  {(readout ?? selection.node.transform?.position ?? [0, 0, 0])
                    .map((value) => Number(value.toFixed(3)))
                    .join(', ')}
                </dd>
                <dt>Rotation</dt>
                <dd>{(selection.node.transform?.rotationDeg ?? [0, 0, 0]).join(', ')}</dd>
                <dt>Scale</dt>
                <dd>{(selection.node.transform?.scale ?? [1, 1, 1]).join(', ')}</dd>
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
