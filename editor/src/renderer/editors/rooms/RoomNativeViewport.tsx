import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useProjectStore } from '@/project/project-store';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { subscribeStageViewportEvents } from '@/preview/stage-viewport-events';
import { RoomViewportTransaction } from '@/preview/room-viewport-transaction';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import type {
  CanvasDropRecord,
  RoomViewportMount,
  RoomViewportTarget,
  StageViewportEditConfig,
} from '../../../shared/preview-protocol';

function sameRoomSelection(
  left: readonly RoomViewportTarget[],
  right: readonly RoomViewportTarget[],
) {
  return (
    left.length === right.length &&
    left.every((item, index) => item.kind === right[index]?.kind && item.id === right[index]?.id)
  );
}

/** Retain the single native Room publication across Edit and Preview.
 * Implicit Canvas Rooms run native semantic Edit directly; explicit Stage
 * stacks grant Room-owned target selection and Stage slot selection/navigation
 * without mutating external Stage records inline.
 */
export function RoomNativeViewport({
  tabId,
  roomId,
  enabled,
  reveal,
  selectMounts,
  semanticEdit = false,
  selection = [],
  fitSignal = 0,
  pendingAddActive = false,
  onPendingAddCancel,
  onAddProjectedPoint,
  onSemanticSelection,
  onZoomChange,
  onDropRecord,
  onApplied,
  onMount,
}: {
  tabId: string;
  roomId: string;
  enabled: boolean;
  reveal: boolean;
  selectMounts: boolean;
  semanticEdit?: boolean;
  selection?: readonly RoomViewportTarget[];
  fitSignal?: number;
  pendingAddActive?: boolean;
  onPendingAddCancel?: () => void;
  onAddProjectedPoint?: (point: { x: number; y: number }) => void;
  onSemanticSelection?: (selection: RoomViewportTarget[]) => void;
  onZoomChange?: (zoom: number) => void;
  onDropRecord?: (record: CanvasDropRecord, point: { x: number; y: number }) => void;
  onApplied?: (result: AppliedPreviewDocumentResult) => void;
  onMount: (
    mount: RoomViewportMount | null,
    open: boolean,
    target?: RoomViewportTarget | null,
  ) => void;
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
      onApplied?.(result);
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
  const semanticSelection = useRef<RoomViewportTarget[]>(selection.map((item) => ({ ...item })));
  const activeConfigRef = useRef<{ configurationId: string; routeId: string } | null>(null);
  const configuredGenerationRef = useRef<number | null>(null);
  const configurationRef = useRef<StageViewportEditConfig | null>(null);
  const transactionRef = useRef<RoomViewportTransaction | null>(null);
  const proofRef = useRef(proof);
  proofRef.current = proof;
  const prepareOverlayRetirement = useCallback((workingRevision: number) => {
    const transaction = transactionRef.current;
    if (!transaction) return;
    const ids = transaction.retiredOverlayIds(workingRevision);
    return { ids, acknowledge: () => transaction.retireIds(ids) };
  }, []);
  const handlePreviewFailure = useCallback((message: string) => {
    transactionRef.current?.clear();
    setError(message);
  }, []);
  const lastFitSignalRef = useRef(fitSignal);
  const requestedFitSignalRef = useRef(fitSignal);
  requestedFitSignalRef.current = fitSignal;
  const syncFit = useCallback((currentLease: PreviewHostLease) => {
    const active = activeConfigRef.current;
    if (!active || requestedFitSignalRef.current === lastFitSignalRef.current) return;
    void currentLease
      .send(async (controller) => {
        if (activeConfigRef.current !== active) return;
        const requested = requestedFitSignalRef.current;
        if (requested === lastFitSignalRef.current) return;
        controller.sendStageInput({ kind: 'room-fit', ...active, fitSignal: requested });
      })
      .catch(() => {});
  }, []);
  const onSemanticSelectionRef = useRef(onSemanticSelection);
  onSemanticSelectionRef.current = onSemanticSelection;
  const onZoomChangeRef = useRef(onZoomChange);
  onZoomChangeRef.current = onZoomChange;
  const onDropRecordRef = useRef(onDropRecord);
  onDropRecordRef.current = onDropRecord;
  const onAddProjectedPointRef = useRef(onAddProjectedPoint);
  onAddProjectedPointRef.current = onAddProjectedPoint;
  const onPendingAddCancelRef = useRef(onPendingAddCancel);
  onPendingAddCancelRef.current = onPendingAddCancel;
  const onMountRef = useRef(onMount);
  onMountRef.current = onMount;

  // Released gestures remain bound to this lease across publication; only
  // their own native command callbacks can advance the transaction baseline.
  const configurationProjectRevision = semanticEdit ? proof?.projectRevision : projectRevision;
  useEffect(() => {
    if (!enabled || (!semanticEdit && !selectMounts) || !lease || !projectInstanceId) return;
    let disposed = false;
    const cancel = (id?: string) => {
      const configuration = configurationRef.current;
      if (disposed || !configuration) return;
      void lease
        .send((controller) =>
          id
            ? controller.finishStageViewportDrag(configuration.configurationId, id)
            : controller.clearStageViewportOverlays(configuration.configurationId),
        )
        .catch(() => {});
    };
    const transaction = semanticEdit ? new RoomViewportTransaction(roomId, cancel) : null;
    transactionRef.current = transaction;
    const unsubscribe = subscribeStageViewportEvents(lease.leaseId, (event) => {
      const configuration = configurationRef.current;
      const active = activeConfigRef.current;
      const proof = proofRef.current;
      if (
        disposed ||
        !configuration ||
        active?.configurationId !== configuration.configurationId ||
        (event.type !== 'room-viewport-selection' &&
          event.type !== 'room-viewport-semantic' &&
          event.type !== 'stage-viewport-drop') ||
        event.configurationId !== configuration.configurationId ||
        useProjectStore.getState().projectInstanceId !== projectInstanceId
      )
        return;
      const exactRevision =
        event.revision === configuration.revision ||
        event.revision === lease.committedFocusedResult()?.revision;
      const currentProject = proof?.projectRevision === useProjectStore.getState().projectRevision;
      if (event.type === 'stage-viewport-drop') {
        if (!semanticEdit || !currentProject || !exactRevision) return false;
        onDropRecordRef.current?.(event.record, { x: event.point[0], y: event.point[1] });
        return true;
      }
      if (event.type === 'room-viewport-semantic') {
        if (!transaction) return false;
        if (event.phase === 'camera') {
          if (event.fitSignal === requestedFitSignalRef.current)
            lastFitSignalRef.current = event.fitSignal;
          onZoomChangeRef.current?.(event.zoom);
          return true;
        }
        if (event.phase === 'cancel') {
          transaction.cancel(event.gestureId);
          return true;
        }
        if (event.phase === 'project-point') {
          if (!currentProject || !exactRevision) return false;
          onAddProjectedPointRef.current?.({ x: event.point[0], y: event.point[1] });
        } else if (event.phase === 'selection') {
          if (!exactRevision || !transaction.canBeginFromPreview(proof?.projectRevision))
            return false;
          semanticSelection.current = event.selection;
          onSemanticSelectionRef.current?.(event.selection);
        } else if (event.phase === 'begin') {
          if (
            !exactRevision ||
            !transaction.begin(event.gestureId, event.selection, proof?.projectRevision)
          )
            cancel(event.gestureId);
        } else {
          if (!transaction.isActive(event.gestureId)) return false;
          void transaction.release(event.gestureId, event.intent).then((result) => {
            if (!disposed && !result.ok) {
              transaction.clear();
              setError(result.diagnostics[0]?.message ?? 'Room viewport command rejected.');
            }
          });
        }
      } else {
        if (semanticEdit || !currentProject || !exactRevision) return false;
        onMountRef.current(event.mount, event.open, event.target ?? null);
      }
      return true;
    });
    return () => {
      disposed = true;
      activeConfigRef.current = null;
      configuredGenerationRef.current = null;
      configurationRef.current = null;
      transactionRef.current = null;
      unsubscribe();
      transaction?.dispose();
      void lease.send((controller) => controller.setStageViewportEdit(null)).catch(() => {});
    };
  }, [enabled, lease, projectInstanceId, roomId, selectMounts, semanticEdit]);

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
    const previous = configurationRef.current;
    const committedGeneration = committed.sampleGeneration ?? null;
    if (
      previous?.revision === committed.revision &&
      activeConfigRef.current &&
      configuredGenerationRef.current === committedGeneration
    )
      return;
    const configuration: StageViewportEditConfig = {
      configurationId: semanticEdit && previous ? previous.configurationId : crypto.randomUUID(),
      routeId: lease.leaseId,
      projectInstanceId,
      recordId: roomId,
      ownerKind: 'room-preview',
      revision: proof.result.revision,
      nodePath: [],
      tool: 'select',
      ...(semanticEdit ? { roomSemantics: true, roomSelection: semanticSelection.current } : {}),
    };
    configurationRef.current = configuration;
    if (!semanticEdit) {
      activeConfigRef.current = null;
      configuredGenerationRef.current = null;
    }
    let disposed = false;
    setError(null);
    void lease
      .send((controller) => controller.setStageViewportEdit(configuration))
      .then(() => {
        if (!disposed) {
          activeConfigRef.current = {
            configurationId: configuration.configurationId,
            routeId: configuration.routeId,
          };
          configuredGenerationRef.current = committedGeneration;
          if (semanticEdit) {
            const active = activeConfigRef.current;
            // Inspector changes made while configuration was in flight must
            // be replayed against the newly admitted configuration.
            if (!sameRoomSelection(configuration.roomSelection ?? [], semanticSelection.current))
              void lease
                .send(async (controller) => {
                  if (activeConfigRef.current !== active) return;
                  controller.sendStageInput({
                    kind: 'room-select',
                    ...active,
                    selection: semanticSelection.current,
                  });
                })
                .catch(() => {});
            syncFit(lease);
          }
        }
      })
      .catch((reason: unknown) => {
        if (!disposed) {
          transactionRef.current?.clear();
          activeConfigRef.current = null;
          configuredGenerationRef.current = null;
          configurationRef.current = null;
          setError(reason instanceof Error ? reason.message : String(reason));
        }
      });
    return () => {
      disposed = true;
    };
  }, [
    enabled,
    lease,
    projectInstanceId,
    configurationProjectRevision,
    proof,
    roomId,
    selectMounts,
    semanticEdit,
    syncFit,
  ]);

  // Synchronize external Room selection changes into the native overlay without
  // tearing down the lease or discarding workspace zoom/pan.
  useEffect(() => {
    const next = selection.map((item) => ({ ...item }));
    if (sameRoomSelection(semanticSelection.current, next)) return;
    semanticSelection.current = next;
    const active = activeConfigRef.current;
    if (!semanticEdit || !lease || !active) return;
    void lease
      .send(async (controller) => {
        if (activeConfigRef.current !== active) return;
        controller.sendStageInput({
          kind: 'room-select',
          configurationId: active.configurationId,
          routeId: active.routeId,
          selection: semanticSelection.current,
        });
      })
      .catch(() => {});
  }, [lease, selection, semanticEdit]);

  useEffect(() => {
    if (!enabled || !semanticEdit) {
      lastFitSignalRef.current = fitSignal;
      return;
    }
    if (lease) syncFit(lease);
  }, [enabled, fitSignal, lease, semanticEdit, syncFit]);

  useEffect(() => {
    if (!pendingAddActive || !semanticEdit) return;
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key !== 'Escape') return;
      event.preventDefault();
      onPendingAddCancelRef.current?.();
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [pendingAddActive, semanticEdit]);

  return (
    <>
      <DerivedPreviewPane
        ownerTabId={tabId}
        previewMode="room"
        enabled={enabled}
        root={root}
        inputs={inputs}
        onFocusedDocumentApplied={applied}
        prepareOverlayRetirement={semanticEdit ? prepareOverlayRetirement : undefined}
        onFocusedDocumentFailure={handlePreviewFailure}
        onLease={setLease}
        revealFocusedDocument={reveal}
      />
      {pendingAddActive && semanticEdit ? (
        <div
          data-testid="room-pending-add-overlay"
          className="absolute inset-0 z-20 cursor-crosshair"
          onPointerDown={(event) => {
            if (event.button !== 0) return;
            const active = activeConfigRef.current;
            if (!lease || !active) return;
            const rect = event.currentTarget.getBoundingClientRect();
            if (rect.width <= 0 || rect.height <= 0) return;
            event.preventDefault();
            const nx = Math.min(1, Math.max(0, (event.clientX - rect.left) / rect.width));
            const ny = Math.min(1, Math.max(0, (event.clientY - rect.top) / rect.height));
            void lease
              .send(async (controller) =>
                controller.sendStageInput({
                  kind: 'room-project-point',
                  configurationId: active.configurationId,
                  routeId: active.routeId,
                  point: [nx, ny],
                }),
              )
              .catch(() => {});
          }}
          onContextMenu={(event) => {
            event.preventDefault();
            onPendingAddCancelRef.current?.();
          }}
        />
      ) : null}
      {(selectMounts || semanticEdit) && error && (
        <div className="absolute bottom-2 left-2 right-2 text-xs text-destructive" role="alert">
          {error}
        </div>
      )}
    </>
  );
}
