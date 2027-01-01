import {
  PreviewPane,
  type PreviewHostLease,
  type PreviewPanePolicy,
} from '@/preview/preview-host-pool';
import { useFocusedPreviewDependencyGraphSnapshot } from '@/project/authoring-dependency-graph-runtime';
import { nativeRendererGraphService } from '@/project/native-authoring-graph-runtime';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { usePreferencesStore } from '@/stores/preferences-store';
import { useTranslation } from 'react-i18next';
import { FocusedSimulationControls } from '@/editors/stages/FocusedSimulationControls';
import { LoaderCircle } from 'lucide-react';
import {
  useCallback,
  useEffect,
  useLayoutEffect,
  useMemo,
  useRef,
  useState,
  type ReactNode,
} from 'react';
import type {
  AppliedPreviewDocumentResult,
  PreviewRootKey,
} from '../../shared/focused-preview-contracts';
import { authoredPreviewEnvironment, effectivePreviewDisplay } from '../../shared/preview-display';
import type {
  PreviewDocument,
  PreviewMode,
  PreviewShortcutMode,
  PreviewTarget,
} from '../../shared/preview-protocol';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import { projectSettingsFromProject } from '../../shared/project-schema/authoring-project-settings';
import {
  FocusedPreviewFreshnessCoordinator,
  type StageOverlayRetirement,
} from './focused-preview-coordinator';
import { usePreviewManagerStore } from './preview-manager-store';

type FocusedProps = {
  ownerTabId: string;
  previewMode: PreviewMode;
  root: PreviewRootKey;
  inputs: unknown;
  previewDocument?: never;
  resetBeforeLoad?: never;
  paneId?: string;
  className?: string;
  hostPolicy?: PreviewPanePolicy;
  shortcutFrameMode?: PreviewShortcutMode;
  enabled?: boolean;
  onFocusedDocumentApplied?: (result: AppliedPreviewDocumentResult) => void;
  prepareOverlayRetirement?: (workingRevision: number) => StageOverlayRetirement | undefined;
  onFocusedDocumentFailure?: (message: string) => void;
  onLease?: (lease: PreviewHostLease | null) => void;
  revealFocusedDocument?: boolean;
  simulationControls?: boolean;
  loadingIndicator?: ReactNode;
  onLoadingChange?: (loading: boolean) => void;
  onPendingVideosChange?: (ids: string[]) => void;
};

type LegacyProps = {
  ownerTabId: string;
  previewMode: PreviewMode;
  previewDocument: PreviewDocument;
  resetBeforeLoad?: boolean;
  root?: never;
  inputs?: never;
  paneId?: string;
  className?: string;
  hostPolicy?: PreviewPanePolicy;
  shortcutFrameMode?: PreviewShortcutMode;
  enabled?: boolean;
};

export function focusedPreviewTarget(root: PreviewRootKey): PreviewTarget {
  return {
    collection:
      root.kind === 'character-preview'
        ? 'characters'
        : root.kind === 'model-preview'
          ? 'assets'
          : root.kind === 'material-preview'
            ? 'materials'
            : root.kind === 'layout-preview'
              ? 'layouts'
              : root.kind === 'shader-preview'
                ? 'shaders'
                : root.kind === 'stage-preview'
                  ? 'stages'
                  : root.kind === 'composition-preview'
                    ? 'compositions'
                    : root.kind === 'text-style-preview'
                      ? 'typography'
                      : root.kind === 'dialogue-speech-preview'
                        ? 'dialogues'
                        : 'rooms',
    entityId: root.recordId,
    kind: root.kind.replace('-preview', ''),
  };
}

export function legacyPreviewContentKey(
  projectInstanceId: string | null,
  previewMode: PreviewMode,
  previewDocument: PreviewDocument,
  previewEnvironment: unknown,
) {
  return JSON.stringify([
    'legacy',
    projectInstanceId,
    previewMode,
    previewDocument,
    previewEnvironment ?? null,
  ]);
}

export function DerivedPreviewPane(props: FocusedProps | LegacyProps) {
  const {
    ownerTabId,
    previewMode,
    paneId = 'main',
    className = 'h-full w-full bg-zinc-950',
    hostPolicy = 'dedicated-while-open',
    shortcutFrameMode,
    enabled = true,
  } = props;
  const previewDisplay = usePreferencesStore((state) => state.previewDisplay);
  const projectDocument = useProjectStore((state) => state.document);
  const project = useProjectStore((state) => state.admittedProject);
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const projectInstanceId = useProjectStore((state) => state.projectInstanceId);
  const projectRevision = useProjectStore((state) => state.projectRevision);
  const nativeWorkingRevision = useCommandStore((state) =>
    projectSessionId === null ||
    state.nativeProjectSessionId !== projectSessionId ||
    state.nativeProjectionRevision !== projectRevision ||
    (state.nativeMutationPending &&
      !state.nativeWorkingSourceProbePending &&
      !state.nativeSavePending) ||
    state.nativeMutationFailure
      ? null
      : state.nativeWorkingRevision,
  );
  const publication = useProjectStore((state) => state.lastMutationPublication);
  const graph = useFocusedPreviewDependencyGraphSnapshot();
  const previousGraph = useMemo(
    () => (graph && projectInstanceId ? nativeRendererGraphService.previousSnapshot() : null),
    [graph, projectInstanceId],
  );
  const [lease, setLease] = useState<PreviewHostLease | null>(null);
  const [readyRevision, setReadyRevision] = useState(0);
  const loadingIndicator = props.root ? props.loadingIndicator : undefined;
  const onLoadingChange = props.root ? props.onLoadingChange : undefined;
  const onPendingVideosChange = props.root ? props.onPendingVideosChange : undefined;
  const trackLoading =
    props.root?.kind === 'room-preview' ||
    loadingIndicator !== undefined ||
    onLoadingChange !== undefined;
  const { t } = useTranslation('workspace');
  const [failedVideos, setFailedVideos] = useState<string[]>([]);
  const [focusedLoading, setFocusedLoading] = useState(trackLoading);
  const coordinatorRef = useRef<FocusedPreviewFreshnessCoordinator | null>(null);
  if (!coordinatorRef.current) coordinatorRef.current = new FocusedPreviewFreshnessCoordinator();

  const root = props.root;
  const inputs = props.inputs;
  const previewDocument = props.previewDocument;
  const resetBeforeLoad = props.resetBeforeLoad ?? false;
  const onFocusedDocumentApplied = props.root ? props.onFocusedDocumentApplied : undefined;
  const prepareOverlayRetirement = props.root ? props.prepareOverlayRetirement : undefined;
  const onFocusedDocumentFailure = props.root ? props.onFocusedDocumentFailure : undefined;
  const revealFocusedDocument = props.root ? (props.revealFocusedDocument ?? true) : true;
  const projectSettings = useMemo(
    () =>
      isAuthoringProjectView(projectDocument)
        ? projectSettingsFromProject(projectDocument)
        : undefined,
    [projectDocument],
  );
  const effectiveDisplay = useMemo(
    () => effectivePreviewDisplay(previewDisplay, projectSettings?.display),
    [previewDisplay, projectSettings?.display],
  );
  const previewEnvironment = useMemo(
    () =>
      previewDocument?.kind === 'layout-preview'
        ? authoredPreviewEnvironment(
            previewDocument,
            effectiveDisplay,
            projectSettings?.display,
            projectSettings?.accessibility,
          )
        : undefined,
    [effectiveDisplay, previewDocument, projectSettings?.accessibility, projectSettings?.display],
  );

  const effectiveInputs = useMemo(
    () =>
      root?.kind === 'layout-preview' ||
      root?.kind === 'stage-preview' ||
      root?.kind === 'model-preview' ||
      root?.kind === 'character-preview' ||
      root?.kind === 'material-preview' ||
      root?.kind === 'composition-preview' ||
      root?.kind === 'text-style-preview' ||
      root?.kind === 'dialogue-speech-preview'
        ? { ...(inputs as Record<string, unknown>), displayPreference: previewDisplay }
        : inputs,
    [inputs, previewDisplay, root?.kind],
  );

  const handleLease = useCallback((nextLease: PreviewHostLease | null) => {
    setLease((current) => {
      if (current && current !== nextLease) coordinatorRef.current?.release(current.leaseId);
      return nextLease;
    });
  }, []);
  const onLease = props.root ? props.onLease : undefined;
  useEffect(() => {
    onLease?.(lease);
    return () => onLease?.(null);
  }, [lease, onLease]);

  useEffect(() => {
    onLoadingChange?.(enabled && Boolean(lease) && focusedLoading);
    return () => onLoadingChange?.(false);
  }, [enabled, focusedLoading, lease, onLoadingChange]);

  useLayoutEffect(() => {
    if (!lease || !root || revealFocusedDocument) return;
    lease.conceal();
  }, [lease, revealFocusedDocument, root]);

  useEffect(() => {
    if (!lease || !project || !projectInstanceId || !root) return;
    coordinatorRef.current?.submit({
      project,
      projectSessionId,
      projectInstanceId,
      projectRevision,
      nativeWorkingRevision,
      affectedPaths:
        publication?.changeSet.projectInstanceId === projectInstanceId &&
        publication.changeSet.projectRevision === projectRevision
          ? publication.changeSet.affectedPaths
          : ['/'],
      graph,
      previousGraph,
      prepareOverlayRetirement,
      root,
      inputs: effectiveInputs,
      lease,
      onPendingVideos: onPendingVideosChange,
      onVideoFailures: setFailedVideos,
      onLoadingChange: trackLoading ? setFocusedLoading : undefined,
      onApplied: (result) => {
        if (result.disposition !== 'superseded')
          usePreviewManagerStore
            .getState()
            .clearPreviewDiagnosticsForTarget(focusedPreviewTarget(root));
        onFocusedDocumentApplied?.(result);
      },
      revealOnApplied: revealFocusedDocument,
      reportBuildFailure: (message) => {
        onFocusedDocumentFailure?.(message);
        usePreviewManagerStore.getState().recordPreviewDiagnostic({
          severity: 'error',
          source: 'manager',
          message,
          target: focusedPreviewTarget(root),
        });
      },
    });
  }, [
    effectiveInputs,
    graph,
    previousGraph,
    lease,
    project,
    projectSessionId,
    projectInstanceId,
    projectRevision,
    nativeWorkingRevision,
    publication,
    readyRevision,
    trackLoading,
    root,
    onPendingVideosChange,
    onFocusedDocumentApplied,
    prepareOverlayRetirement,
    onFocusedDocumentFailure,
    revealFocusedDocument,
  ]);

  useEffect(() => {
    if (!lease) return undefined;
    return lease.subscribeReady(() => setReadyRevision((current) => current + 1));
  }, [lease]);

  useEffect(() => {
    if (!lease || !previewDocument) return;
    const contentKey = legacyPreviewContentKey(
      projectInstanceId,
      previewMode,
      previewDocument,
      previewEnvironment,
    );
    if (lease.committedContentKey() === contentKey) {
      lease.reveal();
      return;
    }
    void (
      resetBeforeLoad
        ? lease.send((controller) => controller.reset()).catch(() => undefined)
        : Promise.resolve()
    )
      .then(() => lease.send((controller) => controller.setPreviewMode(previewMode)))
      .then(() =>
        lease.send((controller) =>
          previewEnvironment === undefined
            ? controller.loadPreviewDocument(previewDocument)
            : controller.loadPreviewDocument(previewDocument, previewEnvironment),
        ),
      )
      .then(() => {
        lease.commitContent(contentKey);
        lease.reveal();
      })
      .catch(() => undefined);
  }, [lease, previewDocument, previewEnvironment, previewMode, projectInstanceId, resetBeforeLoad]);

  useEffect(
    () => () => {
      coordinatorRef.current?.dispose();
      coordinatorRef.current = null;
    },
    [],
  );

  // An applied document that is still concealed is loading to the user; a failed one is not.
  const awaitingReveal = !revealFocusedDocument && Boolean(lease?.committedFocusedResult());
  const pane = (
    <PreviewPane
      ownerTabId={ownerTabId}
      paneId={paneId}
      policy={hostPolicy}
      persistence="derived"
      shortcutFrameMode={shortcutFrameMode}
      mode={previewMode}
      enabled={enabled}
      className={className}
      onLease={handleLease}
    >
      {root?.kind === 'room-preview' && focusedLoading ? (
        <div
          className="flex h-full w-full items-center justify-center"
          role="status"
          aria-label="Loading room preview"
        >
          <LoaderCircle className="h-5 w-5 animate-spin text-muted-foreground" />
        </div>
      ) : null}
    </PreviewPane>
  );
  return (
    <>
      {enabled && lease && (focusedLoading || awaitingReveal) ? loadingIndicator : null}
      {enabled && lease && failedVideos.length > 0 && (
        <div role="status" className="bg-muted px-3 py-2 text-xs text-foreground">
          {t('stageShell.videoPreparationFailed', { assets: failedVideos.join(', ') })}
        </div>
      )}
      {enabled && lease && props.root && props.simulationControls && (
        <FocusedSimulationControls lease={lease} />
      )}
      {pane}
    </>
  );
}
