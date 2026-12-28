import { useCommandStore } from '../commands/command-store';
import { measureProjectEdit } from '../commands/project-edit-timings';
import { nativeGraphAllowsIncompleteTargetDeletion } from '../../main/services/native-semantic-graph-queries';
import { assertNativeSemanticGraphReply } from '../../main/services/native-authoring-worker-contract';
import { stampNativeGraph } from './native-authoring-graph-delta';
import { useProjectStore } from './project-store';
import {
  projectNativeGraphForRenderer,
  projectNativeGraphDelta,
  type NativeRendererGraphSnapshot,
} from './native-authoring-graph-projection';

interface Identity {
  session: string;
  instance: string;
  projectRevision: number;
  nativeRevision: number;
}

function currentIdentity(allowNonContentPending = false): Identity | null {
  const project = useProjectStore.getState();
  const commands = useCommandStore.getState();
  if (
    !project.projectSessionId ||
    !project.projectInstanceId ||
    commands.nativeWorkingRevision === null ||
    commands.nativeProjectSessionId !== project.projectSessionId ||
    commands.nativeProjectionRevision !== project.projectRevision ||
    (commands.nativeMutationPending &&
      !(
        allowNonContentPending &&
        (commands.nativeWorkingSourceProbePending || commands.nativeSavePending)
      )) ||
    commands.nativeMutationFailure
  )
    return null;
  return {
    session: project.projectSessionId,
    instance: project.projectInstanceId,
    projectRevision: project.projectRevision,
    nativeRevision: commands.nativeWorkingRevision,
  };
}

function sameIdentity(left: Identity | null, right: Identity | null) {
  return (
    left === right ||
    Boolean(
      left &&
      right &&
      left.session === right.session &&
      left.instance === right.instance &&
      left.projectRevision === right.projectRevision &&
      left.nativeRevision === right.nativeRevision,
    )
  );
}

class NativeRendererGraphService {
  private readonly listeners = new Set<() => void>();
  private current: NativeRendererGraphSnapshot | null = null;
  private previewCurrent: NativeRendererGraphSnapshot | null = null;
  private displayed: NativeRendererGraphSnapshot | null = null;
  private previous: NativeRendererGraphSnapshot | null = null;
  private resident: NativeRendererGraphSnapshot | null = null;
  private proofEligible = false;
  private externalRefreshPending = false;
  private requested: Identity | null = null;
  private token = 0;
  private version = 0;
  private graphRevision = 0;
  private lastError: string | null = null;

  state = () => this.version;
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  };
  private notify() {
    this.version++;
    for (const listener of this.listeners) listener();
  }
  currentSnapshot(): NativeRendererGraphSnapshot | null {
    const identity = currentIdentity();
    return identity &&
      this.current?.projectInstanceId === identity.instance &&
      this.current.nativeGraph.projectSessionId === identity.session &&
      this.current.projectRevision === identity.projectRevision &&
      this.current.nativeGraph.workingRevision === identity.nativeRevision
      ? this.current
      : null;
  }
  /** Read-only preview graph. Incomplete records are checked against the
   * selected preview's dependency closure before building its document. */
  previewSnapshot(): NativeRendererGraphSnapshot | null {
    // The exact import probe has not published a change. The already
    // admitted preview may remain visible, but destructive commands still
    // require currentSnapshot() and cannot use this exception.
    const identity = currentIdentity(true);
    return identity &&
      this.previewCurrent?.projectInstanceId === identity.instance &&
      this.previewCurrent.nativeGraph.projectSessionId === identity.session &&
      this.previewCurrent.projectRevision === identity.projectRevision &&
      this.previewCurrent.nativeGraph.workingRevision === identity.nativeRevision
      ? this.previewCurrent
      : null;
  }
  deletionSnapshot(
    collection: string,
    entityId: string,
    force = false,
  ): NativeRendererGraphSnapshot | null {
    if (!currentIdentity()) return null;
    const complete = this.currentSnapshot();
    if (complete) return complete;
    const partial = this.previewSnapshot();
    return partial &&
      nativeGraphAllowsIncompleteTargetDeletion(
        partial.nativeGraph,
        {
          kind: 'record',
          collection,
          id: entityId,
        },
        force,
      )
      ? partial
      : null;
  }
  /** Last admitted graph for display only. It can be a prior revision during
   * native mutation/requery and must never authorize destructive commands.
   * Project identity is checked even when the command store is temporarily
   * unable to expose a mutation-ready identity.
   */
  displayedSnapshot(): NativeRendererGraphSnapshot | null {
    const project = useProjectStore.getState();
    return this.displayed?.projectInstanceId === project.projectInstanceId &&
      this.displayed.nativeGraph.projectSessionId === project.projectSessionId
      ? this.displayed
      : null;
  }
  previousSnapshot() {
    const identity = currentIdentity();
    return identity && this.previous?.projectInstanceId === identity.instance
      ? this.previous
      : null;
  }
  error() {
    return this.lastError;
  }
  private residentFor(identity: Identity) {
    return this.resident?.projectInstanceId === identity.instance &&
      this.resident.nativeGraph.projectSessionId === identity.session
      ? this.resident
      : null;
  }
  private suspend(externalRefresh: boolean) {
    const project = useProjectStore.getState();
    const sameProject =
      this.resident?.projectInstanceId === project.projectInstanceId &&
      this.resident.nativeGraph.projectSessionId === project.projectSessionId;
    if (!sameProject) {
      this.resident = null;
      this.current = null;
      this.previewCurrent = null;
      this.previous = null;
      this.proofEligible = false;
      this.externalRefreshPending = false;
    }
    if (
      this.displayed?.projectInstanceId !== project.projectInstanceId ||
      this.displayed.nativeGraph.projectSessionId !== project.projectSessionId
    ) {
      this.displayed = null;
      this.lastError = null;
    }
    if (externalRefresh) {
      this.externalRefreshPending = true;
      this.proofEligible = false;
      this.current = null;
      this.previewCurrent = null;
    }
    this.token++;
    this.requested = null;
    this.notify();
  }
  private stamp(resident: NativeRendererGraphSnapshot, identity: Identity) {
    return Object.freeze({
      ...resident,
      projectRevision: identity.projectRevision,
      nativeGraph: stampNativeGraph(resident.nativeGraph, identity.nativeRevision),
    });
  }
  private admit(projected: NativeRendererGraphSnapshot) {
    const graph = projected.nativeGraph;
    this.resident = projected;
    this.proofEligible = true;
    this.previewCurrent = projected;
    // Projection admission already excludes global incomplete evidence.
    this.displayed = projected;
    if (graph.complete && graph.incompleteOwners.length === 0) {
      this.current = projected;
      this.lastError = null;
    } else {
      this.current = null;
      this.lastError = 'Native semantic graph is incomplete; unsafe editor actions are blocked.';
    }
    this.notify();
  }
  private advanceFromPatchProof(identity: Identity): boolean {
    const resident = this.residentFor(identity);
    const ack = useCommandStore.getState().nativeGraphPatchProof;
    if (
      !resident ||
      !this.proofEligible ||
      !ack ||
      ack.sessionId !== identity.session ||
      ack.instanceId !== identity.instance ||
      ack.projectRevision !== identity.projectRevision ||
      ack.baseWorkingRevision !== resident.nativeGraph.workingRevision ||
      ack.workingRevision !== identity.nativeRevision ||
      ack.proof.graphGeneration !== resident.nativeGraph.graphGeneration ||
      ack.proof.graphComplete !== resident.nativeGraph.complete ||
      ack.proof.incompleteOwners.length !== resident.nativeGraph.incompleteOwners.length ||
      !ack.proof.incompleteOwners.every(
        (owner, index) => owner === resident.nativeGraph.incompleteOwners[index],
      )
    )
      return false;
    this.token++;
    this.requested = identity;
    this.previous = resident;
    this.admit(this.stamp(resident, identity));
    return true;
  }
  refresh(externalRefresh = true) {
    const identity = currentIdentity();
    if (!identity) {
      this.suspend(externalRefresh);
      return Promise.resolve();
    }
    const resident = this.residentFor(identity);
    this.previous = resident;
    if (!resident) {
      this.resident = null;
      this.lastError = null;
    }
    this.externalRefreshPending ||= externalRefresh;
    this.requested = identity;
    // Re-query invalidates mutation authority, but never the visible review.
    // This also protects other commands that do not use Delete's click-time
    // revalidation from relying on physical sources being rechecked.
    this.current = null;
    this.previewCurrent = null;
    this.proofEligible = false;
    const token = ++this.token;
    this.notify();
    const startedAt = performance.now();
    return Promise.resolve()
      .then(() =>
        resident
          ? window.noveltea.nativeProjectSemanticGraph(
              identity.session,
              identity.nativeRevision,
              resident.nativeGraph.graphGeneration,
            )
          : window.noveltea.nativeProjectSemanticGraph(identity.session, identity.nativeRevision),
      )
      .then((reply) => {
        if (token !== this.token || !sameIdentity(identity, currentIdentity())) return;
        if (
          reply.projectSessionId !== identity.session ||
          (reply.mode !== 'full' && reply.generation !== resident?.nativeGraph.generation)
        )
          throw new Error('Native graph reply belongs to a superseded Project revision.');
        assertNativeSemanticGraphReply(
          reply,
          identity.nativeRevision,
          resident?.nativeGraph.graphGeneration,
        );
        if (reply.mode === 'unchanged' && resident) {
          // Asset bytes may change without changing semantic evidence. Preserve
          // the observer-triggered preview invalidation without rebuilding indexes.
          const stamped = this.stamp(resident, identity);
          const externalRefresh = this.externalRefreshPending;
          this.externalRefreshPending = false;
          this.admit(
            externalRefresh
              ? Object.freeze({ ...stamped, graphRevision: ++this.graphRevision })
              : stamped,
          );
        } else {
          if (reply.mode !== 'full' && (!resident || reply.mode !== 'delta'))
            throw new Error('Native graph reply lacks a resident base.');
          const snapshot =
            reply.mode === 'full'
              ? projectNativeGraphForRenderer(reply, identity.instance, identity.projectRevision, {
                  readOnlyScopedPreview: true,
                })
              : projectNativeGraphDelta(resident!, reply, identity.projectRevision, {
                  readOnlyScopedPreview: true,
                });
          this.externalRefreshPending = false;
          this.admit(Object.freeze({ ...snapshot, graphRevision: ++this.graphRevision }));
        }
        measureProjectEdit('native-graph-refresh', startedAt, {
          path: '/',
          sequence: identity.projectRevision,
          ok: true,
        });
      })
      .catch((error: unknown) => {
        if (token !== this.token || !sameIdentity(identity, currentIdentity())) return;
        this.lastError = error instanceof Error ? error.message : String(error);
        this.resident = null;
        this.proofEligible = false;
        this.current = null;
        this.previewCurrent = null;
        this.notify();
      });
  }
  synchronize() {
    const identity = currentIdentity();
    if (!identity) {
      const probeIdentity = currentIdentity(true);
      const commands = useCommandStore.getState();
      if (
        (commands.nativeWorkingSourceProbePending || commands.nativeSavePending) &&
        probeIdentity &&
        sameIdentity(probeIdentity, this.requested) &&
        this.resident?.projectRevision === probeIdentity.projectRevision &&
        this.resident.nativeGraph.workingRevision === probeIdentity.nativeRevision
      )
        return;
      if (
        this.requested ||
        this.resident?.projectInstanceId !== useProjectStore.getState().projectInstanceId
      )
        this.suspend(false);
      return;
    }
    if (!sameIdentity(identity, this.requested) && !this.advanceFromPatchProof(identity))
      void this.refresh(false);
  }
}

export const nativeRendererGraphService = new NativeRendererGraphService();
