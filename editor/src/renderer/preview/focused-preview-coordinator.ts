import type { AuthoringDependencyGraphSnapshot } from '../../shared/authoring-dependency-contracts';
import {
  findPreviewRootsImpactedByPathUnion,
  findPreviewRootsImpactedByPaths,
  recordNodeKey,
  projectFieldNodeKey,
  serializeAuthoringDependencyNodeKey,
} from '../../shared/authoring-graph-queries';
import {
  nativeGraphChangedSourceOwnerPaths,
  nativeGraphImpactedOwnerPaths,
} from '../../main/services/native-semantic-graph-queries';
import type { NativeSemanticGraph } from '../../main/services/native-authoring-worker-contract';
import type { NativeRendererGraphSnapshot } from '../project/native-authoring-graph-projection';
import type {
  AppliedPreviewDocumentResult,
  FocusedPreviewHostCapabilities,
  FocusedRecordPreviewDocument,
  PreviewRootKey,
  StageTransformDelta,
} from '../../shared/focused-preview-contracts';
import { stageTransformDeltaSchema } from '../../shared/focused-preview-contracts';
import { effectivePreviewLocale } from '../../shared/preview-locale';
import { sha256PrefixedUtf8 } from '../../shared/web-crypto';
import { certifiedGraphGeneration, directStageTransforms } from './stage-transform-delta';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import type { PreviewHostLease } from './preview-host-pool';
import { measureProjectEdit } from '@/commands/project-edit-timings';
import {
  canonicalFocusedPreviewInputRevision,
  focusedPreviewAdapterFor,
  validateFocusedPreviewInputs,
} from './focused-preview-adapters';

/** Captured from the queue owning the dispatched overlay prefix, not from
 * whatever queue or revision happens to be current when the host replies. */
export interface StageOverlayRetirement {
  ids: readonly string[];
  acknowledge(): void;
}

export interface FocusedPreviewDesiredState {
  project: AuthoringProject;
  projectSessionId: string | null;
  projectInstanceId: string;
  projectRevision: number;
  /** Undefined only for non-native fixtures; null waits for acknowledged native
   * authority. No renderer Project is ever used to fill native preparation. */
  nativeWorkingRevision?: number | null;
  affectedPaths: readonly string[];
  prepareOverlayRetirement?: (workingRevision: number) => StageOverlayRetirement | undefined;
  graph: AuthoringDependencyGraphSnapshot | null;
  previousGraph?: AuthoringDependencyGraphSnapshot | null;
  root: PreviewRootKey;
  inputs: unknown;
  lease: PreviewHostLease;
  onLoadingChange?(loading: boolean): void;
  onApplied?(result: AppliedPreviewDocumentResult): void;
  revealOnApplied?: boolean;
  onPendingVideos?(ids: string[]): void;
  onVideoFailures?(ids: string[]): void;
  reportBuildFailure?(message: string): void;
}

export class FocusedPreviewFreshnessCoordinator {
  private desired: FocusedPreviewDesiredState | null = null;
  private scheduledFrame = 0;
  private inFlight = false;
  private pending = false;
  private currentApplySequence = 0;
  private desiredGeneration = 0;
  private lastApplied: {
    leaseId: string;
    revision: string;
    transportGeneration: number | null;
    projectInstanceId: string;
    projectRevision: number;
    graphRevision: number | null;
    nativeGraph: NativeSemanticGraph | null;
    rootKeyText: string;
    inputRevision: string;
    activeShaderVariant: string;
    result: AppliedPreviewDocumentResult;
  } | null = null;
  private disposed = false;
  private videoRefresh = false;
  private videoWatch?: AbortController;

  private watchVideos(state: FocusedPreviewDesiredState, ids: string[]) {
    this.videoWatch?.abort();
    const session = state.projectSessionId;
    if (!session || !ids.length) return;
    const watch = new AbortController();
    this.videoWatch = watch;
    // Transform deltas may advance the working revision while the same
    // picture is pending. Always rebuild from the latest admitted state.
    const check = async () => {
      const statuses = await Promise.all(
        ids.map((id) =>
          window.noveltea.videoPreparationStatus(session, id, false).catch(() => null),
        ),
      );
      if (watch.signal.aborted || !this.desired) return;
      if (
        statuses.some(
          (status) => status && status.state !== 'queued' && status.state !== 'preparing',
        )
      ) {
        this.videoRefresh = true;
        this.pending = true;
        this.schedule();
        return;
      }
      const timer = setTimeout(check, 1000);
      watch.signal.onabort = () => clearTimeout(timer);
    };
    void check();
  }

  submit(next: FocusedPreviewDesiredState): void {
    if (this.disposed) return;
    if (
      this.desired?.lease.leaseId !== next.lease.leaseId ||
      this.desired.projectInstanceId !== next.projectInstanceId ||
      this.desired.projectSessionId !== next.projectSessionId ||
      this.desired.root.kind !== next.root.kind ||
      this.desired.root.recordId !== next.root.recordId
    ) {
      this.videoWatch?.abort();
      this.videoRefresh = false;
      next.onPendingVideos?.([]);
    }
    this.desired = next;
    this.desiredGeneration += 1;
    this.pending = true;
    next.onLoadingChange?.(true);
    this.schedule();
  }

  release(leaseId: string): void {
    if (this.desired?.lease.leaseId === leaseId) {
      this.desired.onLoadingChange?.(false);
      this.desired.onPendingVideos?.([]);
      this.videoWatch?.abort();
      this.desired = null;
    }
    if (this.lastApplied?.leaseId === leaseId) this.lastApplied = null;
  }

  dispose(): void {
    this.videoWatch?.abort();
    this.disposed = true;
    this.desired?.onLoadingChange?.(false);
    this.desired = null;
    if (this.scheduledFrame) cancelAnimationFrame(this.scheduledFrame);
  }

  private schedule(): void {
    if (this.scheduledFrame) {
      return;
    }
    this.scheduledFrame = requestAnimationFrame(() => {
      this.scheduledFrame = 0;
      void this.flush();
    });
  }

  private rootKeyText(state: FocusedPreviewDesiredState): string {
    if (state.root.kind === 'text-style-preview')
      return serializeAuthoringDependencyNodeKey(
        projectFieldNodeKey(`/typography/styles/${state.root.recordId}`),
      );
    if (state.root.kind === 'shader-preview')
      throw new Error(
        'Authored Shader focused previews were removed; shader source previews use source tabs.',
      );
    if (state.root.kind === 'stage-preview' && state.root.recordId.startsWith('room:'))
      return serializeAuthoringDependencyNodeKey(
        recordNodeKey('rooms', state.root.recordId.split(':')[1]!),
      );
    const collection =
      state.root.kind === 'character-preview'
        ? 'characters'
        : state.root.kind === 'model-preview'
          ? 'assets'
          : state.root.kind === 'material-preview'
            ? 'materials'
            : state.root.kind === 'layout-preview'
              ? 'layouts'
              : state.root.kind === 'stage-preview'
                ? 'stages'
                : state.root.kind === 'composition-preview'
                  ? 'compositions'
                  : state.root.kind === 'dialogue-speech-preview'
                    ? 'dialogues'
                    : 'rooms';
    return serializeAuthoringDependencyNodeKey(recordNodeKey(collection, state.root.recordId));
  }

  private impacted(
    state: FocusedPreviewDesiredState,
    inputRevision: string,
    activeShaderVariant: string,
  ): boolean {
    if (!this.lastApplied || this.lastApplied.leaseId !== state.lease.leaseId) return true;
    const rootKeyText = this.rootKeyText(state);
    if (
      this.lastApplied.projectInstanceId !== state.projectInstanceId ||
      this.lastApplied.rootKeyText !== rootKeyText ||
      this.lastApplied.inputRevision !== inputRevision ||
      this.lastApplied.activeShaderVariant !== activeShaderVariant
    )
      return true;
    if (
      this.lastApplied.projectRevision === state.projectRevision &&
      this.lastApplied.graphRevision === (state.graph?.graphRevision ?? null)
    )
      return false;
    // A transient external clip is an additional graph root, not an authored
    // edge of the previewed record. Conservatively refresh its pinned closure
    // when the project or physical-source graph changes.
    if (
      (state.root.kind === 'model-preview' || state.root.kind === 'character-preview') &&
      typeof state.inputs === 'object' &&
      state.inputs !== null &&
      'externalVrma' in state.inputs &&
      state.inputs.externalVrma
    )
      return true;
    // A native observer can refresh physical sources without changing the
    // structured Project revision or its mutation publication. Compare the
    // source-proof revisions against the last *applied* graph, not merely the
    // preceding graph publication (unrelated generations may have been skipped).
    if (
      state.graph &&
      'nativeGraph' in state.graph &&
      this.lastApplied.projectRevision === state.projectRevision
    ) {
      const current = (state.graph as NativeRendererGraphSnapshot).nativeGraph;
      const previous = this.lastApplied.nativeGraph;
      if (!previous || state.graph.projectRevision !== state.projectRevision) return true;
      const changed = nativeGraphChangedSourceOwnerPaths(previous, current);
      if (!changed) return true;
      if (
        (state.root.kind === 'text-style-preview' ||
          state.root.kind === 'dialogue-speech-preview') &&
        changed.some((path) =>
          ['/typography', '/localization', '/assets', '/materials', '/shaders'].some(
            (prefix) => path === prefix || path.startsWith(prefix + '/'),
          ),
        )
      )
        return true;
      const owner = focusedPreviewAdapterFor(state.root.kind).owningPath(state.root);
      if (changed.some((path) => path === owner || path.startsWith(`${owner}/`))) return true;
      const facets = ['preview-visual', 'preview-ui', 'resource'] as const;
      return facets.some((facet) =>
        [previous, current].some((graph) =>
          nativeGraphImpactedOwnerPaths(graph, changed, facet).some(
            (path) =>
              path === owner || path.startsWith(`${owner}/`) || owner.startsWith(`${path}/`),
          ),
        ),
      );
    }
    const adapter = focusedPreviewAdapterFor(state.root.kind);
    if (state.affectedPaths.length === 0) return true;
    const owner = adapter.owningPath(state.root);
    const direct = state.affectedPaths.some(
      (path) =>
        path === '/' ||
        path === owner ||
        path.startsWith(`${owner}/`) ||
        owner.startsWith(`${path}/`),
    );
    if (direct) return true;
    if (
      (state.root.kind === 'text-style-preview' || state.root.kind === 'dialogue-speech-preview') &&
      state.affectedPaths.some((path) =>
        ['/typography', '/localization', '/assets', '/materials', '/shaders'].some(
          (prefix) => path === prefix || path.startsWith(prefix + '/'),
        ),
      )
    )
      return true;
    // These Project-level inputs are part of the admitted Room query state,
    // rather than standalone record resources. Trait defaults and manifest
    // instance overrides can change an explicitly admitted property without
    // changing its Definition record. This conservative boundary does not
    // participate in the Stage transform-delta fast path.
    if (
      state.root.kind === 'room-preview' &&
      state.affectedPaths.some((path) =>
        ['/traits', '/interactableInstances'].some(
          (prefix) => path === prefix || path.startsWith(prefix + '/'),
        ),
      )
    )
      return true;
    if (
      !state.graph ||
      state.graph.projectInstanceId !== state.projectInstanceId ||
      state.graph.projectRevision !== state.projectRevision
    )
      return true;
    const previous = state.previousGraph;
    if ('nativeGraph' in state.graph) {
      const current = (state.graph as NativeRendererGraphSnapshot).nativeGraph;
      if (
        !previous ||
        !('nativeGraph' in previous) ||
        previous.projectInstanceId !== state.projectInstanceId ||
        previous.projectRevision !== this.lastApplied.projectRevision
      )
        return true;
      const oldNative = (previous as NativeRendererGraphSnapshot).nativeGraph;
      const facets = ['preview-visual', 'preview-ui', 'resource'] as const;
      return facets.some((facet) =>
        [oldNative, current].some((native) =>
          nativeGraphImpactedOwnerPaths(native, state.affectedPaths, facet).some(
            (path) =>
              path === owner || path.startsWith(`${owner}/`) || owner.startsWith(`${path}/`),
          ),
        ),
      );
    }
    if (
      previous &&
      previous.projectInstanceId === state.projectInstanceId &&
      previous.projectRevision < state.projectRevision
    ) {
      return (
        findPreviewRootsImpactedByPathUnion(
          previous.graph,
          state.graph.graph,
          [rootKeyText],
          state.affectedPaths,
        ).length > 0
      );
    }
    return (
      findPreviewRootsImpactedByPaths(state.graph.graph, [rootKeyText], state.affectedPaths)
        .length > 0
    );
  }

  private async prepareBuild(state: FocusedPreviewDesiredState): Promise<{
    adapter: ReturnType<typeof focusedPreviewAdapterFor>;
    inputs: unknown;
    inputRevision: Awaited<ReturnType<typeof canonicalFocusedPreviewInputRevision>>;
    activeShaderVariant: FocusedPreviewHostCapabilities['activeShaderVariant'];
  } | null> {
    const adapter = focusedPreviewAdapterFor(state.root.kind);
    const native =
      state.nativeWorkingRevision !== undefined && state.root.kind !== 'shader-preview';
    if (native && state.nativeWorkingRevision === null) return null;
    if (
      adapter.topologyDependent &&
      (!state.graph ||
        state.graph.projectInstanceId !== state.projectInstanceId ||
        state.graph.projectRevision !== state.projectRevision ||
        (native &&
          (!('nativeGraph' in state.graph) ||
            (state.graph as NativeRendererGraphSnapshot).nativeGraph.workingRevision !==
              state.nativeWorkingRevision)))
    )
      return null;
    const inputs = validateFocusedPreviewInputs(state.root.kind, state.inputs);
    const activeShaderVariant = state.lease.activeShaderVariant();
    if (!activeShaderVariant) return null;
    const hostCapabilities: FocusedPreviewHostCapabilities = { activeShaderVariant };
    const inputRevision = await canonicalFocusedPreviewInputRevision({
      inputs,
      hostCapabilities,
      ...(native ? { locale: effectivePreviewLocale(state.project) } : {}),
    });
    return { adapter, inputs, inputRevision, activeShaderVariant };
  }

  private async build(
    state: FocusedPreviewDesiredState,
    onVideos: (pending: string[], failed: string[]) => void,
    prepared: NonNullable<Awaited<ReturnType<FocusedPreviewFreshnessCoordinator['prepareBuild']>>>,
  ): Promise<FocusedRecordPreviewDocument | null> {
    const hostCapabilities: FocusedPreviewHostCapabilities = {
      activeShaderVariant: prepared.activeShaderVariant,
    };
    return prepared.adapter.build({
      onVideos,
      project: state.project,
      projectSessionId: state.projectSessionId,
      nativeWorkingRevision: state.nativeWorkingRevision,
      projectInstanceId: state.projectInstanceId,
      projectRevision: state.projectRevision,
      root: state.root,
      inputs: prepared.inputs,
      inputRevision: prepared.inputRevision,
      hostCapabilities,
    });
  }

  private contentKey(
    document: Pick<
      FocusedRecordPreviewDocument,
      'projectInstanceId' | 'kind' | 'recordId' | 'revision'
    >,
    activeShaderVariant: string,
  ): string {
    return [
      'focused',
      document.projectInstanceId,
      document.kind,
      document.recordId,
      document.revision,
      activeShaderVariant,
    ].join(':');
  }

  private async prepareDelta(
    state: FocusedPreviewDesiredState,
    inputRevision: string,
    activeShaderVariant: string,
    transportGeneration: number | null,
    retirement: StageOverlayRetirement | undefined,
  ): Promise<StageTransformDelta | null> {
    const base = this.lastApplied;
    if (
      state.root.kind !== 'stage-preview' ||
      !base ||
      base.leaseId !== state.lease.leaseId ||
      base.transportGeneration !== transportGeneration ||
      base.projectInstanceId !== state.projectInstanceId ||
      base.result.kind !== 'stage-preview' ||
      base.result.recordId !== state.root.recordId ||
      base.inputRevision !== inputRevision ||
      base.activeShaderVariant !== activeShaderVariant ||
      state.projectRevision !== base.projectRevision + 1 ||
      !state.graph ||
      state.graph.projectInstanceId !== state.projectInstanceId ||
      state.graph.projectRevision !== state.projectRevision ||
      !('nativeGraph' in state.graph)
    )
      return null;
    const graph = (state.graph as NativeRendererGraphSnapshot).nativeGraph;
    const generation = certifiedGraphGeneration(graph);
    if (generation === null || generation !== certifiedGraphGeneration(base.nativeGraph))
      return null;
    if (
      !base.nativeGraph ||
      graph.projectSessionId !== state.projectSessionId ||
      graph.projectSessionId !== base.nativeGraph.projectSessionId ||
      graph.workingRevision !== base.nativeGraph.workingRevision + 1
    )
      return null;
    const transforms = directStageTransforms(
      state.project,
      state.root.recordId,
      state.affectedPaths,
    );
    if (!transforms) return null;
    const delta = stageTransformDeltaSchema.safeParse({
      projectInstanceId: state.projectInstanceId,
      recordId: state.root.recordId,
      baseRevision: base.revision,
      nextRevision: await sha256PrefixedUtf8(
        JSON.stringify({
          baseRevision: base.revision,
          projectRevision: state.projectRevision,
          transforms,
        }),
      ),
      retiredOverlayIds: [...(retirement?.ids ?? [])],
      transforms,
    });
    return delta.success ? delta.data : null;
  }

  private async flush(): Promise<void> {
    if (this.inFlight || this.disposed) return;
    const state = this.desired;
    if (!state || !this.pending) return;

    this.inFlight = true;
    try {
      const desiredGeneration = this.desiredGeneration;
      this.pending = false;
      const transportGeneration = state.lease.transportGeneration();
      const replay =
        this.lastApplied?.leaseId === state.lease.leaseId &&
        this.lastApplied.transportGeneration !== transportGeneration;
      let prepared: Awaited<ReturnType<FocusedPreviewFreshnessCoordinator['prepareBuild']>>;
      try {
        prepared = await this.prepareBuild(state);
      } catch (error) {
        if (
          !this.disposed &&
          this.desired === state &&
          desiredGeneration === this.desiredGeneration
        ) {
          state.reportBuildFailure?.(
            error instanceof Error ? error.message : 'Focused preview input preparation failed.',
          );
          state.onLoadingChange?.(false);
        }
        return;
      }
      if (this.disposed || this.desired !== state || desiredGeneration !== this.desiredGeneration)
        return;
      if (!prepared) {
        this.pending = true;
        return;
      }
      const { inputRevision, activeShaderVariant } = prepared;
      if (this.videoRefresh) {
        this.videoRefresh = false;
        this.lastApplied = null;
      }
      const graph =
        state.graph && 'nativeGraph' in state.graph
          ? (state.graph as NativeRendererGraphSnapshot).nativeGraph
          : null;
      const isSpatialPreview =
        state.root.kind === 'stage-preview' ||
        state.root.kind === 'composition-preview' ||
        state.root.kind === 'room-preview';
      const usesTextSamples =
        state.root.kind === 'text-style-preview' || state.root.kind === 'dialogue-speech-preview';
      const retirement =
        graph && isSpatialPreview
          ? state.prepareOverlayRetirement?.(graph.workingRevision)
          : undefined;
      // Even an identical document revision needs a host round trip when
      // released gestures still have to be retired (e.g. a net-zero edit pair).
      const needsRetirement = Boolean(retirement?.ids.length);
      const reconcileVisibility = () => {
        if (state.revealOnApplied === false) state.lease.conceal();
        else state.lease.reveal();
      };
      if (
        !needsRetirement &&
        !replay &&
        !this.impacted(state, inputRevision, activeShaderVariant)
      ) {
        if ((isSpatialPreview || usesTextSamples) && this.lastApplied)
          state.onApplied?.(this.lastApplied.result);
        reconcileVisibility();
        state.onLoadingChange?.(false);
        return;
      }
      const current = () =>
        !this.disposed &&
        this.desired === state &&
        desiredGeneration === this.desiredGeneration &&
        transportGeneration === state.lease.transportGeneration();
      const sameStageTarget = () =>
        !this.disposed &&
        isSpatialPreview &&
        this.desired?.root.kind === state.root.kind &&
        this.desired.root.recordId === state.root.recordId &&
        this.desired.projectInstanceId === state.projectInstanceId &&
        this.desired.projectSessionId === state.projectSessionId &&
        this.desired.lease.leaseId === state.lease.leaseId &&
        transportGeneration === state.lease.transportGeneration() &&
        transportGeneration === this.desired.lease.transportGeneration();
      const publish = (result: AppliedPreviewDocumentResult, contentKey: string) => {
        this.lastApplied = {
          leaseId: state.lease.leaseId,
          revision: result.revision,
          transportGeneration,
          projectInstanceId: state.projectInstanceId,
          projectRevision: state.projectRevision,
          graphRevision: state.graph?.graphRevision ?? null,
          nativeGraph:
            state.graph && 'nativeGraph' in state.graph
              ? (state.graph as NativeRendererGraphSnapshot).nativeGraph
              : null,
          rootKeyText: this.rootKeyText(state),
          inputRevision,
          activeShaderVariant,
          result,
        };
        state.lease.commitContent(contentKey);
        state.lease.commitFocusedResult(result);
        // A verified earlier Stage application is still the host's base.
        // It must not publish freshness, reveal, or loading state for a newer request.
        if (!current()) return;
        state.onApplied?.(result);
        reconcileVisibility();
        state.onLoadingChange?.(false);
      };
      let forceFullReplacement = needsRetirement;
      try {
        const delta = await this.prepareDelta(
          state,
          inputRevision,
          activeShaderVariant,
          transportGeneration,
          retirement,
        );
        if (!current()) return;
        if (delta) {
          forceFullReplacement = true;
          const sequence = state.lease.nextFocusedApplySequence();
          this.currentApplySequence = sequence;
          const resourceGeneration = this.lastApplied!.result.resourceStageGeneration;
          // Dispatch may mutate the host even when its acknowledgment is lost
          // or superseded. No previous proof can authorize content reuse then.
          this.lastApplied = null;
          state.lease.commitContent(null);
          state.lease.commitFocusedResult(null);
          const startedAt = performance.now();
          const result = await state.lease.send((controller) =>
            controller.applyStageTransformDelta(delta, sequence),
          );
          measureProjectEdit('stage-focused-delta', startedAt, {
            path: `/stages/${state.root.recordId}`,
            sequence: state.projectRevision,
          });
          if (sequence !== this.currentApplySequence || !sameStageTarget()) return;
          if (
            result.disposition === 'applied' &&
            result.kind === 'stage-preview' &&
            result.projectInstanceId === delta.projectInstanceId &&
            result.recordId === delta.recordId &&
            result.revision === delta.nextRevision &&
            result.resourceStageGeneration === resourceGeneration
          ) {
            retirement?.acknowledge();
            publish(result, this.contentKey(result, activeShaderVariant));
            return;
          }
          // An untrustworthy acknowledgment cannot authorize another delta.
          this.lastApplied = null;
          if (!current()) return;
        }
      } catch {
        if (!current()) return;
        // Native rejection, timeout, or unavailable delta transport: rebuild.
        this.lastApplied = null;
      }
      let document: FocusedRecordPreviewDocument | null;
      try {
        const startedAt = performance.now();
        document = await this.build(
          state,
          (pending, failed) => {
            if (!current()) return;
            this.watchVideos(state, pending);
            state.onPendingVideos?.(pending);
            state.onVideoFailures?.(failed);
          },
          prepared,
        );
        if (!document) {
          if (current()) state.onLoadingChange?.(false);
          return;
        }
        if (state.root.kind === 'stage-preview')
          measureProjectEdit('stage-focused-build', startedAt, {
            path: `/stages/${state.root.recordId}`,
            sequence: state.projectRevision,
          });
      } catch (error) {
        if (
          !this.disposed &&
          this.desired === state &&
          desiredGeneration === this.desiredGeneration
        ) {
          state.reportBuildFailure?.(
            error instanceof Error
              ? error.message
              : 'Focused preview document construction failed.',
          );
          state.onLoadingChange?.(false);
        }
        return;
      }
      if (this.disposed || this.desired !== state || desiredGeneration !== this.desiredGeneration)
        return;
      const contentKey = this.contentKey(document, activeShaderVariant);
      const retainedContent = state.lease.committedContentKey() === contentKey;
      const retainedResult = state.lease.committedFocusedResult();
      const matchingLastApplied =
        this.lastApplied?.leaseId === state.lease.leaseId &&
        this.lastApplied.revision === document.revision;
      const reusableResult = matchingLastApplied
        ? this.lastApplied!.result
        : retainedResult?.projectInstanceId === state.projectInstanceId &&
            retainedResult.kind === state.root.kind &&
            retainedResult.recordId === state.root.recordId &&
            retainedResult.revision === document.revision
          ? retainedResult
          : null;
      if (!forceFullReplacement && retainedContent && reusableResult) {
        state.onApplied?.(reusableResult);
        if (state.revealOnApplied === false) state.lease.conceal();
        else state.lease.reveal();
        state.onLoadingChange?.(false);
        return;
      }
      const retainedContentNeedsResult = retainedContent && !reusableResult;
      const impactedResult =
        forceFullReplacement ||
        retainedContentNeedsResult ||
        replay ||
        this.impacted(state, inputRevision, activeShaderVariant);
      if (!impactedResult) {
        if ((isSpatialPreview || usesTextSamples) && this.lastApplied)
          state.onApplied?.(this.lastApplied.result);
        reconcileVisibility();
        state.onLoadingChange?.(false);
        return;
      }
      if (
        !forceFullReplacement &&
        !replay &&
        this.lastApplied?.leaseId === state.lease.leaseId &&
        this.lastApplied.revision === document.revision
      ) {
        if (isSpatialPreview || usesTextSamples) state.onApplied?.(this.lastApplied.result);
        reconcileVisibility();
        state.onLoadingChange?.(false);
        return;
      }

      const sequence = state.lease.nextFocusedApplySequence();
      this.currentApplySequence = sequence;
      try {
        const startedAt = performance.now();
        const retired = retirement?.ids ?? [];
        // Keep the last acknowledged content while the host attempts an in-place
        // Stage reconciliation. A new acknowledgment replaces this proof; a
        // failed dispatch must not advertise the unacknowledged revision.
        const result = await state.lease.send((controller) =>
          retired.length
            ? controller.applyFocusedEditorDocument(document, sequence, [...retired])
            : controller.applyFocusedEditorDocument(document, sequence),
        );
        if (state.root.kind === 'stage-preview')
          measureProjectEdit('stage-focused-apply', startedAt, {
            path: `/stages/${state.root.recordId}`,
            sequence: state.projectRevision,
          });
        if (sequence !== this.currentApplySequence) return;
        if (
          usesTextSamples &&
          current() &&
          (result.disposition === 'superseded' ||
            result.kind !== document.kind ||
            result.projectInstanceId !== document.projectInstanceId ||
            result.recordId !== document.recordId ||
            result.revision !== document.revision)
        ) {
          this.lastApplied = null;
          state.lease.commitContent(null);
          state.lease.commitFocusedResult(null);
          throw new Error('Text preview acknowledgment did not match the dispatched document.');
        }
        if (isSpatialPreview) {
          if (!sameStageTarget()) return;
          if (
            result.disposition === 'superseded' ||
            result.kind !== document.kind ||
            result.projectInstanceId !== document.projectInstanceId ||
            result.recordId !== document.recordId ||
            result.revision !== document.revision
          ) {
            this.lastApplied = null;
            state.lease.commitContent(null);
            state.lease.commitFocusedResult(null);
            throw new Error('Stage preview acknowledgment did not match the dispatched document.');
          }
          retirement?.acknowledge();
        } else if (!current()) return;
        publish(result, contentKey);
      } catch (error) {
        if (isSpatialPreview && sameStageTarget()) {
          this.lastApplied = null;
          state.lease.commitContent(null);
          state.lease.commitFocusedResult(null);
        }
        if (
          this.desired?.lease.leaseId === state.lease.leaseId &&
          desiredGeneration === this.desiredGeneration
        ) {
          state.reportBuildFailure?.(
            error instanceof Error ? error.message : 'Focused preview application failed.',
          );
          state.onLoadingChange?.(false);
        }
      }
    } finally {
      this.inFlight = false;
      if (this.pending) this.schedule();
    }
  }
}
