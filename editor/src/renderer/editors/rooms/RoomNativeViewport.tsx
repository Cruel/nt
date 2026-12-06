import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useProjectStore } from '@/project/project-store';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { subscribeStageViewportEvents } from '@/preview/stage-viewport-events';
import { RoomViewportTransaction } from '@/preview/room-viewport-transaction';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import type {
  RoomViewportMount,
  RoomViewportTarget,
  StageViewportEditConfig,
} from '../../../shared/preview-protocol';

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
  semanticEdit = false,
  onSemanticSelection,
  onApplied,
  onMount,
}: {
  tabId: string;
  roomId: string;
  enabled: boolean;
  reveal: boolean;
  selectMounts: boolean;
  /** Native implicit-Room cutover is admitted separately from mount picking. */
  semanticEdit?: boolean;
  onSemanticSelection?: (selection: RoomViewportTarget[]) => void;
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
  const semanticSelection = useRef<RoomViewportTarget[]>([]);
  const onSemanticSelectionRef = useRef(onSemanticSelection);
  onSemanticSelectionRef.current = onSemanticSelection;
  // The released disposable image may remain until the actual native
  // publication, not merely until the CommandBus updates the Project store.
  // New gestures still require the exact current project revision.
  const configurationProjectRevision = semanticEdit ? proof?.projectRevision : projectRevision;
  useEffect(() => {
    if (
      !enabled ||
      (!selectMounts && !semanticEdit) ||
      (selectMounts && semanticEdit) ||
      !lease ||
      !projectInstanceId ||
      !proof ||
      proof.projectRevision !== configurationProjectRevision ||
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
      ...(semanticEdit ? { roomSemantics: true, roomSelection: semanticSelection.current } : {}),
    };
    let disposed = false;
    let admitted = false;
    setError(null);
    const cancel = () => {
      if (disposed) return;
      void lease
        .send(async (controller) =>
          controller.sendStageInput({
            kind: 'cancel',
            configurationId: configuration.configurationId,
            routeId: configuration.routeId,
          }),
        )
        .catch(() => {});
    };
    const transaction = semanticEdit ? new RoomViewportTransaction(roomId, cancel) : null;
    const unsubscribe = subscribeStageViewportEvents(lease.leaseId, (event) => {
      if (
        disposed ||
        !admitted ||
        (event.type !== 'room-viewport-selection' && event.type !== 'room-viewport-semantic') ||
        event.configurationId !== configuration.configurationId ||
        event.revision !== configuration.revision ||
        useProjectStore.getState().projectInstanceId !== projectInstanceId
      )
        return;
      if (event.type === 'room-viewport-semantic') {
        if (!transaction) return false;
        if (event.phase === 'cancel') {
          transaction.cancel(event.gestureId);
          return true;
        }
        if (useProjectStore.getState().projectRevision !== configurationProjectRevision) {
          cancel();
          return true;
        }
        if (event.phase === 'selection') {
          semanticSelection.current = event.selection;
          onSemanticSelectionRef.current?.(event.selection);
        } else if (event.phase === 'begin') {
          if (!transaction.begin(event.gestureId, event.selection, proof.projectRevision)) cancel();
        } else {
          void transaction.release(event.gestureId, event.intent).then((result) => {
            if (!disposed && !result.ok) {
              cancel();
              setError(result.diagnostics[0]?.message ?? 'Room viewport command rejected.');
            }
          });
        }
      } else {
        if (
          semanticEdit ||
          useProjectStore.getState().projectRevision !== configurationProjectRevision
        )
          return false;
        onMount(event.mount, event.open);
      }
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
      transaction?.dispose();
      void lease.send((controller) => controller.setStageViewportEdit(null)).catch(() => {});
    };
  }, [
    enabled,
    lease,
    onMount,
    projectInstanceId,
    configurationProjectRevision,
    proof,
    roomId,
    selectMounts,
    semanticEdit,
  ]);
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
      {(selectMounts || semanticEdit) && error && (
        <div className="absolute bottom-2 left-2 right-2 text-xs text-destructive" role="alert">
          {error}
        </div>
      )}
    </>
  );
}
