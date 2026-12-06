import { useCallback, useEffect, useMemo, useState } from 'react';
import { useProjectStore } from '@/project/project-store';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { subscribeStageViewportEvents } from '@/preview/stage-viewport-events';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import type { RoomViewportMount, StageViewportEditConfig } from '../../../shared/preview-protocol';

/** Retain the single native Room publication across Edit and Preview.
 * Explicit stacks grant only mount selection/navigation, not Stage mutations.
 * The implicit Canvas continues using its existing Edit adapter until parity.
 */
export function RoomNativeViewport({
  tabId,
  roomId,
  enabled,
  reveal,
  selectMounts,
  onApplied,
  onMount,
}: {
  tabId: string;
  roomId: string;
  enabled: boolean;
  reveal: boolean;
  selectMounts: boolean;
  onApplied: (result: AppliedPreviewDocumentResult) => void;
  onMount: (mount: RoomViewportMount | null, open: boolean) => void;
}) {
  const projectInstanceId = useProjectStore((state) => state.projectInstanceId);
  const projectRevision = useProjectStore((state) => state.projectRevision);
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [proof, setProof] = useState<{
    projectRevision: number;
    result: AppliedPreviewDocumentResult;
  } | null>(null);
  const root = useMemo(() => ({ kind: 'room-preview' as const, recordId: roomId }), [roomId]);
  const inputs = useMemo(() => ({ displayPreference: { mode: 'project' } }), []);
  const applied = useCallback(
    (result: AppliedPreviewDocumentResult) => {
      onApplied(result);
      if (
        result.disposition !== 'superseded' &&
        result.kind === 'room-preview' &&
        result.recordId === roomId &&
        result.projectInstanceId === projectInstanceId
      )
        setProof((prior) =>
          prior?.projectRevision === projectRevision && prior.result === result
            ? prior
            : { projectRevision, result },
        );
    },
    [onApplied, projectInstanceId, projectRevision, roomId],
  );
  const [error, setError] = useState<string | null>(null);
  useEffect(() => {
    if (
      !enabled ||
      !selectMounts ||
      !lease ||
      !projectInstanceId ||
      proof?.projectRevision !== projectRevision ||
      proof.result.projectInstanceId !== projectInstanceId ||
      proof.result.recordId !== roomId
    )
      return;
    const committed = lease.committedFocusedResult();
    if (
      committed?.kind !== 'room-preview' ||
      committed.projectInstanceId !== projectInstanceId ||
      committed.recordId !== roomId ||
      committed.revision !== proof.result.revision
    )
      return;
    const configuration: StageViewportEditConfig = {
      configurationId: crypto.randomUUID(),
      routeId: lease.leaseId,
      projectInstanceId,
      recordId: roomId,
      ownerKind: 'room-preview',
      revision: proof.result.revision,
      nodePath: [],
      tool: 'select',
    };
    let disposed = false;
    let admitted = false;
    setError(null);
    const unsubscribe = subscribeStageViewportEvents(lease.leaseId, (event) => {
      if (
        disposed ||
        !admitted ||
        event.type !== 'room-viewport-selection' ||
        event.configurationId !== configuration.configurationId ||
        event.revision !== configuration.revision ||
        useProjectStore.getState().projectRevision !== projectRevision ||
        useProjectStore.getState().projectInstanceId !== projectInstanceId
      )
        return;
      onMount(event.mount, event.open);
      return true;
    });
    void lease
      .send((controller) => controller.setStageViewportEdit(configuration))
      .then(() => {
        if (!disposed) admitted = true;
      })
      .catch((reason: unknown) => {
        if (!disposed) setError(reason instanceof Error ? reason.message : String(reason));
      });
    return () => {
      disposed = true;
      unsubscribe();
      void lease.send((controller) => controller.setStageViewportEdit(null)).catch(() => {});
    };
  }, [enabled, lease, onMount, projectInstanceId, projectRevision, proof, roomId, selectMounts]);
  return (
    <>
      <DerivedPreviewPane
        ownerTabId={tabId}
        previewMode="room"
        enabled={enabled}
        root={root}
        inputs={inputs}
        onFocusedDocumentApplied={applied}
        onLease={setLease}
        revealFocusedDocument={reveal}
      />
      {selectMounts && error && (
        <div className="absolute bottom-2 left-2 right-2 text-xs text-destructive" role="alert">
          {error}
        </div>
      )}
    </>
  );
}
