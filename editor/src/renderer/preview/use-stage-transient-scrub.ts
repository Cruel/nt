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

/**
 * Show a visibility change at once, before the edit is saved. The saved document then replaces it.
 * This is only a shortcut: if the host cannot show it, the saved document still arrives.
 * Returns a function that restores the previous picture if the edit is rejected.
 */
export function previewStageVisibility(
  lease: PreviewHostLease,
  identity: StageTransientScrubIdentity,
  nodePath: readonly string[],
  visible: boolean,
): () => void {
  const base = {
    projectInstanceId: identity.projectInstanceId,
    recordId: identity.recordId,
    baseRevision: identity.revision,
    generation: identity.generation,
  };
  const patch = { ...base, requestSeq: ++nextTransientRequestSeq };
  // Mark it committed so the host does not replay it over a later document, such as an Undo.
  const committed = { ...base, requestSeq: ++nextTransientRequestSeq };
  void lease
    .send(async (controller) => {
      await controller.applyStageTransientPatch({
        ...patch,
        nodePath: [...nodePath],
        ops: [{ op: 'add', path: '/visible', value: visible }],
      });
      await controller.markStageTransientCommitted(committed);
    })
    .catch(() => undefined);
  return () => {
    const clear = { ...base, requestSeq: ++nextTransientRequestSeq };
    void lease
      .send((controller) => controller.clearStageTransientPatch(clear))
      .catch(() => undefined);
  };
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
  const activeOpsRef = useRef<readonly StageTransientPatchOp[] | null>(null);
  const dispatchedTargetRef = useRef<ActiveTransientTarget | null>(null);
  const prevIdentityRef = useRef({
    lease,
    projectInstanceId,
    recordId,
    revision,
    generation,
    nodePathKey,
  });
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

  const notifyCommittedDispatched = useCallback((target: ActiveTransientTarget) => {
    const clear: StageTransientClear = {
      projectInstanceId: target.projectInstanceId,
      recordId: target.recordId,
      baseRevision: target.baseRevision,
      generation: target.generation,
      requestSeq: ++nextTransientRequestSeq,
    };
    void target.lease
      .send((controller) =>
        controller.markStageTransientCommitted
          ? controller.markStageTransientCommitted(clear)
          : Promise.resolve(),
      )
      .catch(() => undefined);
  }, []);

  const cancel = useCallback(() => {
    epochRef.current += 1;
    activeOpsRef.current = null;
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
        // Flush the latest coalesced patch (or re-dispatch active scrub ops onto
        // an advanced revision/generation) immediately upon settlement without
        // waiting for another animation frame.
        const nextTarget = targetRef.current;
        if (!nextTarget) return;
        const nextOps =
          pendingOpsRef.current ??
          (dispatchedTargetRef.current !== nextTarget ? activeOpsRef.current : null);
        if (nextOps && nextOps.length > 0) {
          pendingOpsRef.current = nextOps;
          if (frameRef.current !== null) {
            cancelAnimationFrame(frameRef.current);
            frameRef.current = null;
          }
          flush();
        }
      });
  }, []);

  const previewOps = useCallback(
    (ops: readonly StageTransientPatchOp[]) => {
      if (ops.length === 0 || !targetRef.current) return;
      activeOpsRef.current = ops;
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
      activeOpsRef.current = null;
      cancelScheduled();
      const dispatched = dispatchedTargetRef.current;
      if (dispatched) notifyCommittedDispatched(dispatched);
    },
    [cancel, cancelScheduled, notifyCommittedDispatched],
  );

  // Reconcile active transient patches when identity or target changes:
  // - Switching lease, project/record, or nodePath cancels the old patch
  //   (skipping clear RPC if the same lease/project/record already superseded it).
  // - Advancing revision (with or without a generation bump) on the same
  //   (lease, projectInstanceId, recordId, nodePath) clears WASM's transient
  //   slot on the new commit; if a new drag is actively in progress
  //   (activeOpsRef !== null), immediately re-dispatch it onto the new revision.
  // - A generation change without a revision advance clears the old generation.
  useEffect(() => {
    const prev = prevIdentityRef.current;
    prevIdentityRef.current = {
      lease,
      projectInstanceId,
      recordId,
      revision,
      generation,
      nodePathKey,
    };

    const sameScope =
      prev.lease === lease &&
      prev.projectInstanceId === projectInstanceId &&
      prev.recordId === recordId &&
      prev.nodePathKey === nodePathKey;

    if (!sameScope) {
      const dispatched = dispatchedTargetRef.current;
      if (
        dispatched &&
        lease === dispatched.lease &&
        projectInstanceId === dispatched.projectInstanceId &&
        recordId === dispatched.recordId &&
        revision !== null &&
        revision !== dispatched.baseRevision
      ) {
        epochRef.current += 1;
        activeOpsRef.current = null;
        cancelScheduled();
        dispatchedTargetRef.current = null;
        return;
      }
      cancel();
      return;
    }

    if (prev.revision !== revision) {
      const activeOps = activeOpsRef.current;
      epochRef.current += 1;
      dispatchedTargetRef.current = null;
      if (activeOps && activeOps.length > 0 && targetRef.current) {
        if (frameRef.current !== null) {
          cancelAnimationFrame(frameRef.current);
          frameRef.current = null;
        }
        pendingOpsRef.current = activeOps;
        if (!inFlightRef.current) {
          flush();
        }
      } else {
        cancelScheduled();
      }
      return;
    }

    if (prev.generation !== generation) {
      cancel();
    }
  }, [
    lease,
    projectInstanceId,
    recordId,
    revision,
    generation,
    nodePathKey,
    cancel,
    cancelScheduled,
    flush,
  ]);

  // Clear any still-active transient patch on unmount unless it was already
  // superseded by a newer revision on the same lease/project/record.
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
        activeOpsRef.current = null;
        cancelScheduled();
        dispatchedTargetRef.current = null;
        return;
      }
      cancel();
    };
  }, [cancel, cancelScheduled]);

  return useMemo(
    () => ({
      previewOps,
      cancel,
      markCommitted,
    }),
    [previewOps, cancel, markCommitted],
  );
}
