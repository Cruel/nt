import { useCallback, useEffect, useMemo, useRef } from 'react';
import type {
  StageTransientClear,
  StageTransientPatchOp,
} from '../../shared/focused-preview-contracts';
import type { PreviewHostLease } from './preview-host-pool';

// Keep one monotonic sequence authority across remounts and leases so late
// transient patches or clears can never overtake newer requests in WASM.
let nextTransientRequestSeq = 0;

export interface StageTransientScrubIdentity {
  projectInstanceId: string;
  recordId: string;
  revision: string;
  generation: number;
}

export interface StageTransientScrubController {
  previewOps: (ops: readonly StageTransientPatchOp[]) => void;
  cancel: () => void;
  markCommitted: (changed: boolean) => void;
}

interface ActiveTransientTarget {
  lease: PreviewHostLease;
  projectInstanceId: string;
  recordId: string;
  baseRevision: string;
  generation: number;
  nodePath: readonly string[];
}

export function useStageTransientScrub(
  lease: PreviewHostLease | null,
  identity: StageTransientScrubIdentity | null,
  nodePath: readonly string[] | null,
  onError?: (message: string) => void,
): StageTransientScrubController {
  const projectInstanceId = identity?.projectInstanceId ?? null;
  const recordId = identity?.recordId ?? null;
  const revision = identity?.revision ?? null;
  const generation = identity?.generation ?? null;
  const nodePathKey = nodePath && nodePath.length > 0 ? JSON.stringify(nodePath) : '';

  const currentTarget = useMemo<ActiveTransientTarget | null>(() => {
    if (!lease || !projectInstanceId || !recordId || !revision || !generation || !nodePathKey)
      return null;
    return {
      lease,
      projectInstanceId,
      recordId,
      baseRevision: revision,
      generation,
      nodePath: JSON.parse(nodePathKey) as string[],
    };
  }, [lease, projectInstanceId, recordId, revision, generation, nodePathKey]);

  const targetRef = useRef<ActiveTransientTarget | null>(currentTarget);
  targetRef.current = currentTarget;
  const latestRevisionRef = useRef<string | null>(revision);
  latestRevisionRef.current = revision;
  const latestLeaseRef = useRef<PreviewHostLease | null>(lease);
  latestLeaseRef.current = lease;
  const latestProjectInstanceIdRef = useRef<string | null>(projectInstanceId);
  latestProjectInstanceIdRef.current = projectInstanceId;
  const latestRecordIdRef = useRef<string | null>(recordId);
  latestRecordIdRef.current = recordId;
  const onErrorRef = useRef(onError);
  onErrorRef.current = onError;

  const frameRef = useRef<number | null>(null);
  const inFlightRef = useRef(false);
  const pendingOpsRef = useRef<readonly StageTransientPatchOp[] | null>(null);
  const dispatchedTargetRef = useRef<ActiveTransientTarget | null>(null);
  const lastSequenceRef = useRef(0);
  const epochRef = useRef(0);

  const cancelScheduled = useCallback(() => {
    if (frameRef.current !== null) {
      cancelAnimationFrame(frameRef.current);
      frameRef.current = null;
    }
    pendingOpsRef.current = null;
  }, []);

  const clearDispatched = useCallback((target: ActiveTransientTarget) => {
    const clear: StageTransientClear = {
      projectInstanceId: target.projectInstanceId,
      recordId: target.recordId,
      baseRevision: target.baseRevision,
      generation: target.generation,
      requestSeq: ++nextTransientRequestSeq,
    };
    void target.lease
      .send((controller) => controller.clearStageTransientPatch(clear))
      .catch(() => undefined);
  }, []);

  const cancel = useCallback(() => {
    epochRef.current += 1;
    cancelScheduled();
    const dispatched = dispatchedTargetRef.current;
    dispatchedTargetRef.current = null;
    if (dispatched) clearDispatched(dispatched);
  }, [cancelScheduled, clearDispatched]);

  const flush = useCallback(() => {
    frameRef.current = null;
    const ops = pendingOpsRef.current;
    const target = targetRef.current;
    if (!ops || ops.length === 0 || !target || inFlightRef.current) return;
    pendingOpsRef.current = null;
    inFlightRef.current = true;
    dispatchedTargetRef.current = target;
    const requestSeq = ++nextTransientRequestSeq;
    lastSequenceRef.current = requestSeq;
    const epoch = epochRef.current;

    void target.lease
      .send((controller) =>
        controller.applyStageTransientPatch({
          projectInstanceId: target.projectInstanceId,
          recordId: target.recordId,
          baseRevision: target.baseRevision,
          generation: target.generation,
          requestSeq,
          nodePath: [...target.nodePath],
          ops: [...ops],
        }),
      )
      .catch((error: unknown) => {
        if (epochRef.current === epoch && requestSeq === lastSequenceRef.current)
          onErrorRef.current?.(error instanceof Error ? error.message : String(error));
      })
      .finally(() => {
        inFlightRef.current = false;
        // Flush the latest coalesced patch immediately upon settlement without
        // waiting for another animation frame.
        if (
          epochRef.current === epoch &&
          pendingOpsRef.current &&
          pendingOpsRef.current.length > 0 &&
          targetRef.current === target
        ) {
          flush();
        }
      });
  }, []);

  const previewOps = useCallback(
    (ops: readonly StageTransientPatchOp[]) => {
      if (ops.length === 0 || !targetRef.current) return;
      pendingOpsRef.current = ops;
      if (inFlightRef.current || frameRef.current !== null) return;
      frameRef.current = requestAnimationFrame(flush);
    },
    [flush],
  );

  const markCommitted = useCallback(
    (changed: boolean) => {
      if (!changed) {
        cancel();
        return;
      }
      // Stop queueing new transient frames while leaving the active transient
      // pose in place in WASM until the authoritative commit supersedes it.
      epochRef.current += 1;
      cancelScheduled();
    },
    [cancel, cancelScheduled],
  );

  // Cancel and clear any active transient patch when unmounting or switching
  // lease, project/record, presentation generation, or target nodePath.
  // If the same lease/project/record already advanced to a newer revision,
  // WASM's authoritative apply atomically superseded the transient patch.
  useEffect(() => {
    return () => {
      const dispatched = dispatchedTargetRef.current;
      if (
        dispatched &&
        latestLeaseRef.current === dispatched.lease &&
        latestProjectInstanceIdRef.current === dispatched.projectInstanceId &&
        latestRecordIdRef.current === dispatched.recordId &&
        latestRevisionRef.current !== null &&
        latestRevisionRef.current !== dispatched.baseRevision
      ) {
        epochRef.current += 1;
        cancelScheduled();
        dispatchedTargetRef.current = null;
        return;
      }
      cancel();
    };
  }, [lease, projectInstanceId, recordId, generation, nodePathKey, cancel, cancelScheduled]);

  // Clear local tracking when the committed revision advances on the same live
  // generation without triggering the cleanup above.
  useEffect(() => {
    const dispatched = dispatchedTargetRef.current;
    if (dispatched && dispatched.baseRevision !== revision) {
      epochRef.current += 1;
      cancelScheduled();
      dispatchedTargetRef.current = null;
    }
  }, [revision, cancelScheduled]);

  return useMemo(
    () => ({
      previewOps,
      cancel,
      markCommitted,
    }),
    [previewOps, cancel, markCommitted],
  );
}
