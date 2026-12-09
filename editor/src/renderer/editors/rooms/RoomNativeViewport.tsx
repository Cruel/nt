import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useProjectStore } from '@/project/project-store';
import { DerivedPreviewPane } from '@/preview/DerivedPreviewPane';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { subscribeStageViewportEvents } from '@/preview/stage-viewport-events';
import type { AppliedPreviewDocumentResult } from '../../../shared/focused-preview-contracts';
import type { RoomViewportMount, StageViewportEditConfig } from '../../../shared/preview-protocol';

/** The full Room stack is a preview and mount navigator. Geometry editing is
 * performed only by the native Stage viewport for the selected Stage owner. */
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
  onApplied?: (result: AppliedPreviewDocumentResult) => void;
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
  const activeConfigRef = useRef<string | null>(null);
  const configuredGenerationRef = useRef<number | null>(null);
  const configurationRef = useRef<StageViewportEditConfig | null>(null);
  const proofRef = useRef(proof);
  proofRef.current = proof;
  const onMountRef = useRef(onMount);
  onMountRef.current = onMount;

  useEffect(() => {
    if (!enabled || !selectMounts || !lease || !projectInstanceId) return;
    const unsubscribe = subscribeStageViewportEvents(lease.leaseId, (event) => {
      const configuration = configurationRef.current;
      const current = useProjectStore.getState();
      if (
        event.type !== 'room-viewport-selection' ||
        !configuration ||
        activeConfigRef.current !== configuration.configurationId ||
        event.configurationId !== configuration.configurationId ||
        event.revision !== lease.committedFocusedResult()?.revision ||
        event.revision !== configuration.revision ||
        current.projectInstanceId !== projectInstanceId ||
        proofRef.current?.projectRevision !== current.projectRevision
      )
        return false;
      onMountRef.current(event.mount, event.open);
      return true;
    });
    return () => {
      activeConfigRef.current = null;
      configuredGenerationRef.current = null;
      configurationRef.current = null;
      unsubscribe();
      void lease.send((controller) => controller.setStageViewportEdit(null)).catch(() => {});
    };
  }, [enabled, lease, projectInstanceId, roomId, selectMounts]);

  useEffect(() => {
    if (
      !enabled ||
      !selectMounts ||
      !lease ||
      !projectInstanceId ||
      !proof ||
      proof.projectRevision !== projectRevision ||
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
    const committedGeneration = committed.sampleGeneration ?? null;
    if (
      configurationRef.current?.revision === committed.revision &&
      activeConfigRef.current &&
      configuredGenerationRef.current === committedGeneration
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
    configurationRef.current = configuration;
    activeConfigRef.current = null;
    configuredGenerationRef.current = null;
    let disposed = false;
    setError(null);
    void lease
      .send((controller) => controller.setStageViewportEdit(configuration))
      .then(() => {
        if (!disposed) {
          activeConfigRef.current = configuration.configurationId;
          configuredGenerationRef.current = committedGeneration;
        }
      })
      .catch((reason: unknown) => {
        if (!disposed) {
          activeConfigRef.current = null;
          configurationRef.current = null;
          setError(reason instanceof Error ? reason.message : String(reason));
        }
      });
    return () => {
      disposed = true;
    };
  }, [enabled, lease, projectInstanceId, projectRevision, proof, roomId, selectMounts]);

  return (
    <>
      <DerivedPreviewPane
        ownerTabId={tabId}
        previewMode="room"
        enabled={enabled}
        root={root}
        inputs={inputs}
        onFocusedDocumentApplied={applied}
        onFocusedDocumentFailure={setError}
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
