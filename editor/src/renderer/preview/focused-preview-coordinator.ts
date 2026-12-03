import type {
  AuthoringDependencyGraphDiagnostic,
  AuthoringDependencyGraphSnapshot,
} from '../../shared/authoring-dependency-contracts';
import {
  findPreviewRootsImpactedByPathUnion,
  findPreviewRootsImpactedByPaths,
  recordNodeKey,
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
} from '../../shared/focused-preview-contracts';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import type { AuthoringSourceAnalysisArtifact } from '../../shared/project-schema/authoring-lua-analysis';
import type { PreviewHostLease } from './preview-host-pool';
import { measureProjectEdit } from '@/commands/project-edit-timings';
import {
  canonicalFocusedPreviewInputRevision,
  focusedPreviewAdapterFor,
  validateFocusedPreviewInputs,
} from './focused-preview-adapters';

export interface FocusedPreviewDesiredState {
  project: AuthoringProject;
  projectSessionId: string | null;
  projectInstanceId: string;
  projectRevision: number;
  affectedPaths: readonly string[];
  graph: AuthoringDependencyGraphSnapshot | null;
  previousGraph?: AuthoringDependencyGraphSnapshot | null;
  sourceAnalysis: readonly AuthoringSourceAnalysisArtifact<AuthoringDependencyGraphDiagnostic>[];
  root: PreviewRootKey;
  inputs: unknown;
  lease: PreviewHostLease;
  onLoadingChange?(loading: boolean): void;
  onApplied?(result: AppliedPreviewDocumentResult): void;
  revealOnApplied?: boolean;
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

  submit(next: FocusedPreviewDesiredState): void {
    if (this.disposed) return;
    this.desired = next;
    this.desiredGeneration += 1;
    this.pending = true;
    next.onLoadingChange?.(true);
    this.schedule();
  }

  release(leaseId: string): void {
    if (this.desired?.lease.leaseId === leaseId) {
      this.desired.onLoadingChange?.(false);
      this.desired = null;
    }
    if (this.lastApplied?.leaseId === leaseId) this.lastApplied = null;
  }

  dispose(): void {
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
    if (state.root.kind === 'shader-preview')
      throw new Error(
        'Authored Shader focused previews were removed; shader source previews use source tabs.',
      );
    const collection =
      state.root.kind === 'layout-preview'
        ? 'layouts'
        : state.root.kind === 'stage-preview'
          ? 'stages'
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
    if (
      adapter.topologyDependent &&
      (!state.graph ||
        state.graph.projectInstanceId !== state.projectInstanceId ||
        state.graph.projectRevision !== state.projectRevision)
    )
      return null;
    const inputs = validateFocusedPreviewInputs(state.root.kind, state.inputs);
    const activeShaderVariant = state.lease.activeShaderVariant();
    if (!activeShaderVariant) return null;
    const hostCapabilities: FocusedPreviewHostCapabilities = { activeShaderVariant };
    const inputRevision = await canonicalFocusedPreviewInputRevision({ inputs, hostCapabilities });
    return { adapter, inputs, inputRevision, activeShaderVariant };
  }

  private async build(
    state: FocusedPreviewDesiredState,
    prepared: NonNullable<Awaited<ReturnType<FocusedPreviewFreshnessCoordinator['prepareBuild']>>>,
  ): Promise<FocusedRecordPreviewDocument> {
    const hostCapabilities: FocusedPreviewHostCapabilities = {
      activeShaderVariant: prepared.activeShaderVariant,
    };
    return prepared.adapter.build({
      project: state.project,
      projectSessionId: state.projectSessionId,
      projectInstanceId: state.projectInstanceId,
      projectRevision: state.projectRevision,
      root: state.root,
      inputs: prepared.inputs,
      inputRevision: prepared.inputRevision,
      graph: state.graph,
      sourceAnalysis: state.sourceAnalysis,
      hostCapabilities,
    });
  }

  private contentKey(document: FocusedRecordPreviewDocument, activeShaderVariant: string): string {
    return [
      'focused',
      document.projectInstanceId,
      document.kind,
      document.recordId,
      document.revision,
      activeShaderVariant,
    ].join(':');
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
      const reconcileVisibility = () => {
        if (state.revealOnApplied === false) state.lease.conceal();
        else state.lease.reveal();
      };
      if (!replay && !this.impacted(state, inputRevision, activeShaderVariant)) {
        if (state.root.kind === 'stage-preview' && this.lastApplied)
          state.onApplied?.(this.lastApplied.result);
        reconcileVisibility();
        state.onLoadingChange?.(false);
        return;
      }
      let document: FocusedRecordPreviewDocument;
      try {
        const startedAt = performance.now();
        document = await this.build(state, prepared);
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
      if (retainedContent && reusableResult) {
        state.onApplied?.(reusableResult);
        if (state.revealOnApplied === false) state.lease.conceal();
        else state.lease.reveal();
        state.onLoadingChange?.(false);
        return;
      }
      const retainedContentNeedsResult = retainedContent && !reusableResult;
      const impactedResult =
        retainedContentNeedsResult ||
        replay ||
        this.impacted(state, inputRevision, activeShaderVariant);
      if (!impactedResult) {
        if (state.root.kind === 'stage-preview' && this.lastApplied)
          state.onApplied?.(this.lastApplied.result);
        reconcileVisibility();
        state.onLoadingChange?.(false);
        return;
      }
      if (
        !replay &&
        this.lastApplied?.leaseId === state.lease.leaseId &&
        this.lastApplied.revision === document.revision
      ) {
        if (state.root.kind === 'stage-preview') state.onApplied?.(this.lastApplied.result);
        reconcileVisibility();
        state.onLoadingChange?.(false);
        return;
      }

      const sequence = state.lease.nextFocusedApplySequence();
      this.currentApplySequence = sequence;
      try {
        const startedAt = performance.now();
        const result = await state.lease.send((controller) =>
          controller.applyFocusedEditorDocument(document, sequence),
        );
        if (state.root.kind === 'stage-preview')
          measureProjectEdit('stage-focused-apply', startedAt, {
            path: `/stages/${state.root.recordId}`,
            sequence: state.projectRevision,
          });
        if (
          this.desired?.lease.leaseId !== state.lease.leaseId ||
          sequence !== this.currentApplySequence ||
          desiredGeneration !== this.desiredGeneration
        )
          return;
        this.lastApplied = {
          leaseId: state.lease.leaseId,
          revision: document.revision,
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
        state.onApplied?.(result);
        state.lease.commitContent(contentKey);
        state.lease.commitFocusedResult(result);
        if (state.revealOnApplied === false) state.lease.conceal();
        else state.lease.reveal();
        state.onLoadingChange?.(false);
      } catch (error) {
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
