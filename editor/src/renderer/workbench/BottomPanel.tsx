import { ChevronDown, ChevronUp, Sparkles } from 'lucide-react';
import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { useCommandStore } from '@/commands/command-store';
import {
  DiagnosticList,
  type DiagnosticRecordGroup,
  type EditorDiagnosticItem,
} from '@/diagnostics/DiagnosticList';
import {
  parseJsonPointer,
  resolveProjectDiagnosticTarget,
  resolveRepairDiagnosticTarget,
} from '@/diagnostics/diagnostic-navigation';
import { useProjectStore } from '@/project/project-store';
import { useNativeValidationChecking } from '@/project/native-project-diagnostics';
import {
  candidateVisibleDiagnostics,
  candidateReadyToOpen,
  useCandidateRepairStore,
} from '@/project/candidate-repair-store';
import { useRepairPromptStore } from '@/project/repair-prompt-store';
import {
  repairDiagnosticKey,
  repairDiagnosticOwnerIsDirty,
  repairDiagnosticOwnerPath,
  selectedRepairDiagnostics,
} from '@/project/repair-prompt';
import { useProjectSourceStore } from '@/project/project-source-store';
import { useEntityUsagesStore } from '@/project/entity-usages-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { usePreferencesStore } from '@/stores/preferences-store';
import {
  authoringCollectionKeys,
  type AuthoringCollectionKey,
} from '../../shared/project-schema/authoring-collections';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import {
  availableBottomPanelDefinitions,
  type BottomPanelId,
  resolveAvailableBottomPanelId,
  useBottomPanelStore,
} from './bottom-panel-store';
import { BackgroundTasksPanel } from './BackgroundTasksPanel';
import { ReferencesPanel } from './ReferencesPanel';
import { PreviewDiagnosticsPanel } from './PreviewDiagnosticsPanel';
import { useBackgroundProcessingStore } from '@/video/background-processing-store';
import { ShaderCompilePanel } from '@/shaders/ShaderCompilePanel';
import { PackageExportPanel } from '@/export/PackageExportPanel';
import { usePackageExportStore } from '@/export/package-export-store';
import { TestPlaybackPanel } from './TestPlaybackPanel';
import { TerminalPanel } from './TerminalPanel';
import { ToolingPanel } from './ToolingPanel';
import { AssetPerformancePanel } from '@/asset-profiler/AssetPerformancePanel';
import { usePreviewManagerStore } from '@/preview/preview-manager-store';
import { terminalHasUnreadAttention, useTerminalAttentionStore } from './terminal-attention-store';
import { selectWindowTerminalSession } from './terminal-window-host';
import { useWorkbenchStore } from './workbench-store';
import { buildCandidateRepairTab } from './editor-registry';
import { navigateToWorkbenchTarget } from './workbench-navigation';
import { dispatchWorkspaceToolbarCommand } from '@/workspace/workspace-toolbar-events';

const diagnosticSeverityOrder = { error: 0, warning: 1, info: 2 } as const;

function sortProblemsBySeverity<T extends { severity: keyof typeof diagnosticSeverityOrder }>(
  items: readonly T[],
): T[] {
  // Sort only the displayed findings. Preserve validation order within
  // each severity, and leave the source list intact for prompt generation.
  return [...items].sort(
    (left, right) =>
      diagnosticSeverityOrder[left.severity] - diagnosticSeverityOrder[right.severity],
  );
}

function ProblemsPanel() {
  const { t } = useTranslation('workspace');
  const diagnostics = useWorkspaceStore((state) => state.diagnostics);
  const filters = usePreferencesStore((state) => state.problemsSeverityFilters);
  const toggleSeverity = usePreferencesStore((state) => state.toggleProblemsSeverity);
  const checking = useNativeValidationChecking();
  const orderedDiagnostics = useMemo(
    () => sortProblemsBySeverity(diagnostics.filter((item) => filters[item.severity])),
    [diagnostics, filters],
  );
  const candidateEntries = useCandidateRepairStore((state) => state.entries);
  const candidates = Object.values(candidateEntries);
  const developerMode = usePreferencesStore((state) => state.developerMode);
  const projectDocument = useProjectStore((state) => state.document);
  const savedDocument = useProjectStore((state) => state.savedDocument);
  const sourceFiles = useProjectSourceStore((state) => state.files);
  const sourceBuffers = useProjectSourceStore((state) => state.buffersById);
  const project = isAuthoringProjectView(projectDocument) ? projectDocument : null;
  const dirtyOwnerFor = useMemo(() => {
    const dirtyOwners = new Map<string, boolean>();
    return (diagnostic: Parameters<typeof repairDiagnosticOwnerPath>[0]) => {
      const owner = repairDiagnosticOwnerPath(diagnostic);
      let dirty = dirtyOwners.get(owner);
      if (dirty === undefined) {
        dirty = repairDiagnosticOwnerIsDirty(diagnostic, savedDocument, projectDocument);
        dirtyOwners.set(owner, dirty);
      }
      return dirty;
    };
  }, [savedDocument, projectDocument]);
  const dirtySourcePaths = useMemo(
    () =>
      new Set(
        sourceFiles
          .filter((file) => sourceBuffers[file.id]?.dirty === true)
          .map((file) => file.projectRelativePath),
      ),
    [sourceFiles, sourceBuffers],
  );
  const prepareDiagnostic = useCallback(
    (_item: EditorDiagnosticItem, index: number) => {
      const diagnostic = orderedDiagnostics[index]!;
      const dirtyOwner = dirtyOwnerFor(diagnostic);
      return {
        ...diagnostic,
        dirtyOwner:
          dirtyOwner ||
          (diagnostic.sourcePath !== undefined && dirtySourcePaths.has(diagnostic.sourcePath)),
        // Normal native findings describe semantic records, even when the diagnostic
        // also includes a physical YAML source path. Prefer the record's current
        // label/editor. Exact source-location and malformed-source findings still
        // navigate to their physical file; external working files have no saved target.
        target:
          diagnostic.observedAgainst === 'working-file'
            ? null
            : project
              ? ((diagnostic.observedAgainst === 'working' &&
                diagnostic.line === undefined &&
                !/(?:syntax|parse|malformed|invalid.source|source.invalid|invalid.yaml|yaml.invalid|normalization)/iu.test(
                  diagnostic.code ?? '',
                )
                  ? resolveProjectDiagnosticTarget(project, diagnostic.path)
                  : null) ?? resolveProjectDiagnosticTarget(project, diagnostic, sourceFiles))
              : null,
      };
    },
    [orderedDiagnostics, project, sourceFiles, dirtyOwnerFor, dirtySourcePaths],
  );
  const groupByRecord = useCallback(
    (_item: EditorDiagnosticItem, index: number): DiagnosticRecordGroup | null => {
      const diagnostic = orderedDiagnostics[index]!;
      const path = repairDiagnosticOwnerPath(diagnostic);
      const [collection, id] = parseJsonPointer(path);
      if (!id || !authoringCollectionKeys.includes(collection as AuthoringCollectionKey))
        return null;
      const key = collection as AuthoringCollectionKey;
      return { key: path, collection: key, label: project?.[key]?.[id]?.label || id };
    },
    [orderedDiagnostics, project],
  );
  const projectSessionId = useProjectStore(
    (state) => state.projectSessionId ?? state.projectInstanceId,
  );
  const activeProjectSessionId = useProjectStore((state) => state.projectSessionId);
  const backgroundTasks = useBackgroundProcessingStore((state) => state.snapshot.tasks);
  const failedVideoTasks = useMemo(
    () => (filters.error ? backgroundTasks.filter((task) => task.state === 'failed') : []),
    [backgroundTasks, filters.error],
  );
  const requestPrompt = useRepairPromptStore((state) => state.request);
  const errors = diagnostics.some((item) => item.severity === 'error');
  const actionable = diagnostics.some((item) => item.severity !== 'info');
  return (
    <div className="space-y-3 p-3 text-xs">
      <div className="flex flex-wrap items-center gap-1">
        {(['error', 'warning', 'info'] as const).map((severity) => (
          <Button
            key={severity}
            size="sm"
            variant={filters[severity] ? 'secondary' : 'outline'}
            aria-pressed={filters[severity]}
            onClick={() => toggleSeverity(severity)}
          >
            {t(`bottomPanel.problemsFilters.${severity}`)}
          </Button>
        ))}
        {checking ? (
          <span role="status" className="text-muted-foreground">
            {t('bottomPanel.problemsFilters.checking')}
          </span>
        ) : null}
      </div>
      {orderedDiagnostics.length === 0 &&
      candidates.length === 0 &&
      failedVideoTasks.length === 0 ? (
        <p className="text-muted-foreground">
          {t(
            diagnostics.length
              ? 'bottomPanel.problemsFilters.noMatches'
              : 'bottomPanel.empty.problems',
          )}
        </p>
      ) : null}
      {failedVideoTasks.length > 0 ? (
        <div className="space-y-2" data-testid="video-preparation-problems">
          {failedVideoTasks.map((task) => (
            <div
              key={task.id}
              className="flex flex-wrap items-center justify-between gap-2 rounded border border-destructive/40 bg-destructive/5 p-2"
            >
              <div className="min-w-0 flex-1 space-y-0.5">
                <div className="flex flex-wrap items-center gap-2">
                  <Badge variant="destructive">{t('videoPreparation.failed')}</Badge>
                  {task.assetId ? (
                    <button
                      type="button"
                      className="truncate font-medium underline-offset-2 hover:underline"
                      onClick={() => {
                        if (!project) return;
                        const target = resolveProjectDiagnosticTarget(
                          project,
                          `/assets/${task.assetId}`,
                        );
                        if (target) navigateToWorkbenchTarget(target);
                      }}
                    >
                      {task.clipLabel}
                    </button>
                  ) : (
                    <span className="truncate font-medium">{task.clipLabel}</span>
                  )}
                </div>
                <p className="text-destructive">
                  {task.failureKind
                    ? `${t(`backgroundTasks.failureKinds.${task.failureKind}`)}: `
                    : ''}
                  {task.message ?? t('videoPreparation.failed')}
                </p>
              </div>
              <div className="flex shrink-0 items-center gap-1">
                {activeProjectSessionId && task.assetId ? (
                  <Button
                    size="sm"
                    variant="outline"
                    onClick={() => {
                      void window.noveltea
                        .retryVideoPreparation(activeProjectSessionId, task.assetId!)
                        .then(() =>
                          useBackgroundProcessingStore.getState().refresh(activeProjectSessionId),
                        );
                    }}
                  >
                    {t('backgroundTasks.retry')}
                  </Button>
                ) : null}
                {task.assetId ? (
                  <Button
                    size="sm"
                    variant="outline"
                    onClick={() => {
                      if (!project) return;
                      const target = resolveProjectDiagnosticTarget(
                        project,
                        `/assets/${task.assetId}`,
                      );
                      if (target) navigateToWorkbenchTarget(target);
                    }}
                  >
                    {t('backgroundTasks.replaceSource')}
                  </Button>
                ) : null}
              </div>
            </div>
          ))}
        </div>
      ) : null}
      {projectSessionId && actionable ? (
        <div className="flex flex-wrap gap-1">
          <Button
            size="sm"
            variant="outline"
            onClick={() => requestPrompt({ kind: 'active', id: projectSessionId, scope: 'all' })}
          >
            {t('repairPrompt.fixAll')}
          </Button>
          <Button
            size="sm"
            variant="outline"
            disabled={!errors}
            onClick={() => requestPrompt({ kind: 'active', id: projectSessionId, scope: 'errors' })}
          >
            {t('repairPrompt.fixAllErrors')}
          </Button>
        </div>
      ) : null}
      <DiagnosticList
        key={projectSessionId ?? 'no-project'}
        items={orderedDiagnostics}
        groupByRecord={groupByRecord}
        prepareItem={prepareDiagnostic}
        showPath={developerMode}
        compact
        virtualize
        onExplain={
          projectSessionId
            ? (_item, index) => {
                const diagnostic = orderedDiagnostics[index]!;
                requestPrompt({
                  kind: 'active',
                  intent: 'explain',
                  id: projectSessionId,
                  scope: 'one',
                  selectedKey: repairDiagnosticKey(diagnostic),
                });
              }
            : undefined
        }
        onFix={
          projectSessionId
            ? (_item, index) => {
                const diagnostic = orderedDiagnostics[index]!;
                if (
                  !requestPrompt({
                    kind: 'active',
                    id: projectSessionId,
                    scope: 'one',
                    selectedKey: repairDiagnosticKey(diagnostic),
                  })
                )
                  return;
                if (project) {
                  const target = resolveRepairDiagnosticTarget(project, diagnostic, sourceFiles);
                  if (target) navigateToWorkbenchTarget(target);
                }
              }
            : undefined
        }
      />
      {candidates.map((candidate) => {
        const tab = buildCandidateRepairTab(candidate.id, candidate.root);
        const candidateDiagnostics = sortProblemsBySeverity(candidateVisibleDiagnostics(candidate));
        const readyToOpen = candidateReadyToOpen(candidate);
        const dirty = Boolean(candidate.source && candidate.buffer !== candidate.source.text);
        const canFix =
          !candidate.admitted &&
          !dirty &&
          !candidate.diagnosticsNeedRefresh &&
          candidateDiagnostics.some((diagnostic) => diagnostic.severity === 'error');
        return (
          <div key={candidate.id} className="space-y-1" data-candidate-problems={candidate.id}>
            <div className="flex items-center gap-2">
              <span className="min-w-0 flex-1 truncate font-medium" title={candidate.root}>
                {candidate.root}
              </span>
              <Badge variant="secondary">{candidateDiagnostics.length}</Badge>
              <Button
                size="sm"
                variant="outline"
                className="h-7"
                onClick={() => navigateToWorkbenchTarget({ tab })}
              >
                {t('candidateRepair.manualEdit')}
              </Button>
              {readyToOpen ? (
                <Button
                  size="sm"
                  className="h-7"
                  onClick={() =>
                    dispatchWorkspaceToolbarCommand({
                      command: 'open-project',
                      projectPath: candidate.root,
                      repairCandidateId: candidate.id,
                      readyRevision: candidate.status.revision,
                    })
                  }
                >
                  {t('candidateRepair.ready.openProject')}
                </Button>
              ) : (
                <Button
                  size="sm"
                  variant="outline"
                  className="h-7"
                  disabled={!canFix}
                  title={
                    dirty || candidate.diagnosticsNeedRefresh
                      ? t('repairPrompt.candidateRefresh')
                      : undefined
                  }
                  onClick={() =>
                    requestPrompt({ kind: 'candidate', id: candidate.id, scope: 'errors' })
                  }
                >
                  {t('candidateRepair.fixWithAi')}
                  <Sparkles data-icon="inline-end" aria-hidden="true" />
                </Button>
              )}
            </div>
            <DiagnosticList
              items={candidateDiagnostics.map((item) => ({
                ...item,
                observedAgainst:
                  dirty && (item.sourcePath === 'project.yaml' || item.path === '/project.yaml')
                    ? ('working' as const)
                    : ('disk' as const),
                target:
                  item.sourcePath && item.sourcePath !== 'project.yaml'
                    ? null
                    : {
                        tab,
                        target: {
                          id: 'source.line',
                          payload: { line: item.line ?? 1, column: item.column ?? 1 },
                        },
                      },
              }))}
              compact
              virtualize
              showPath={developerMode}
            />
          </div>
        );
      })}
    </div>
  );
}

function OutputPanel() {
  const { t } = useTranslation('workspace');
  const timeline = useWorkspaceStore((state) => state.timeline);
  if (timeline.length === 0) {
    return <p className="p-3 text-xs text-muted-foreground">{t('bottomPanel.empty.output')}</p>;
  }
  return (
    <div className="space-y-2 p-3">
      {timeline.map((entry) => (
        <div key={entry.id} className="rounded border p-2 text-xs">
          <div className="flex items-center gap-2">
            <Badge variant="outline">{entry.source}</Badge>
            <span>{entry.message}</span>
          </div>
        </div>
      ))}
    </div>
  );
}

function RuntimeEventsPanel() {
  const { t } = useTranslation('workspace');
  const events = useWorkspaceStore((state) => state.runtimeEvents);
  const lostRecordCount = useWorkspaceStore((state) => state.runtimeConsoleLostRecordCount);
  const clearRuntimeEvents = useWorkspaceStore((state) => state.clearRuntimeEvents);
  const runtimeConsoleClearHandler = useWorkspaceStore((state) => state.runtimeConsoleClearHandler);
  const [severity, setSeverity] = useState<'all' | 'info' | 'warning' | 'error'>('all');
  const [category, setCategory] = useState('all');
  const [query, setQuery] = useState('');
  const [frozen, setFrozen] = useState(false);
  const [frozenEvents, setFrozenEvents] = useState(events);
  const [autoscroll, setAutoscroll] = useState(true);
  const listRef = useRef<HTMLDivElement | null>(null);
  const visibleEvents = frozen ? frozenEvents : events;
  const categories = useMemo(
    () => [...new Set(visibleEvents.map((entry) => entry.category ?? 'runtime'))].sort(),
    [visibleEvents],
  );
  const filteredEvents = useMemo(() => {
    const needle = query.trim().toLocaleLowerCase();
    return visibleEvents.filter((entry) => {
      const entryCategory = entry.category ?? 'runtime';
      if (severity !== 'all' && entry.severity !== severity) return false;
      if (category !== 'all' && entryCategory !== category) return false;
      if (!needle) return true;
      const source = entry.source
        ? `${entry.source.chunk}${entry.source.line ? `:${entry.source.line}` : ''}`
        : '';
      return `${entry.label} ${entry.detail ?? ''} ${entryCategory} ${source}`
        .toLocaleLowerCase()
        .includes(needle);
    });
  }, [category, query, severity, visibleEvents]);

  useEffect(() => {
    if (!autoscroll || frozen || !listRef.current) return;
    listRef.current.scrollTop = 0;
  }, [autoscroll, filteredEvents, frozen]);

  if (events.length === 0 && !frozen) {
    return (
      <p className="p-3 text-xs text-muted-foreground">{t('bottomPanel.empty.previewEvents')}</p>
    );
  }
  return (
    <div className="space-y-2 p-2">
      <div className="flex items-center gap-2">
        <select
          aria-label={t('bottomPanel.console.severityLabel')}
          className="h-7 rounded border bg-background px-2 text-xs"
          value={severity}
          onChange={(event) => setSeverity(event.target.value as typeof severity)}
        >
          <option value="all">{t('bottomPanel.console.severities.all')}</option>
          <option value="info">{t('bottomPanel.console.severities.info')}</option>
          <option value="warning">{t('bottomPanel.console.severities.warning')}</option>
          <option value="error">{t('bottomPanel.console.severities.error')}</option>
        </select>
        <select
          aria-label={t('bottomPanel.console.categoryLabel')}
          className="h-7 rounded border bg-background px-2 text-xs"
          value={category}
          onChange={(event) => setCategory(event.target.value)}
        >
          <option value="all">{t('bottomPanel.console.categoriesAll')}</option>
          {categories.map((value) => (
            <option key={value} value={value}>
              {value}
            </option>
          ))}
        </select>
        <input
          aria-label={t('bottomPanel.console.textFilterLabel')}
          className="h-7 min-w-40 flex-1 rounded border bg-background px-2 text-xs"
          placeholder={t('bottomPanel.console.filterPlaceholder')}
          value={query}
          onChange={(event) => setQuery(event.target.value)}
        />
        <Button
          size="sm"
          variant={frozen ? 'secondary' : 'outline'}
          className="h-7"
          aria-pressed={frozen}
          onClick={() => {
            if (!frozen) setFrozenEvents(events);
            setFrozen((value) => !value);
          }}
        >
          {frozen ? t('bottomPanel.console.unfreeze') : t('bottomPanel.console.freeze')}
        </Button>
        <Button
          size="sm"
          variant={autoscroll ? 'secondary' : 'outline'}
          className="h-7"
          aria-pressed={autoscroll}
          onClick={() => setAutoscroll((value) => !value)}
        >
          {t('bottomPanel.console.autoscroll')}
        </Button>
        <Button
          size="sm"
          variant="outline"
          className="h-7"
          onClick={() => {
            clearRuntimeEvents();
            setFrozenEvents([]);
            void runtimeConsoleClearHandler?.().catch(() => undefined);
          }}
        >
          {t('bottomPanel.console.clear')}
        </Button>
      </div>
      {lostRecordCount ? (
        <div className="rounded border px-2 py-1 text-xs text-muted-foreground">
          {t(
            lostRecordCount === '1'
              ? 'bottomPanel.console.historyGap_one'
              : 'bottomPanel.console.historyGap_other',
            { count: lostRecordCount },
          )}
        </div>
      ) : null}
      {frozen ? (
        <div className="text-xs text-muted-foreground">{t('bottomPanel.console.frozen')}</div>
      ) : null}
      {filteredEvents.length === 0 ? (
        <p className="px-1 py-2 text-xs text-muted-foreground">
          {t('bottomPanel.console.noMatches')}
        </p>
      ) : null}
      <div ref={listRef} className="max-h-96 space-y-1 overflow-auto">
        {filteredEvents.map((entry) => (
          <div key={entry.id} className="rounded border bg-card/40 px-2 py-1.5 text-xs">
            <div className="flex items-center gap-2">
              <Badge
                variant={
                  entry.severity === 'error'
                    ? 'destructive'
                    : entry.severity === 'warning'
                      ? 'secondary'
                      : 'outline'
                }
              >
                {entry.severity}
              </Badge>
              <Badge variant="outline">{entry.category ?? 'runtime'}</Badge>
              <span className="font-medium">{entry.label}</span>
            </div>
            {entry.detail ? (
              <div className="mt-1 font-mono text-[11px] text-muted-foreground">{entry.detail}</div>
            ) : null}
            {entry.source ? (
              <div className="mt-1 font-mono text-[10px] text-muted-foreground">
                {entry.source.chunk}
                {entry.source.line ? `:${entry.source.line}` : ''}
              </div>
            ) : null}
            {entry.globalSequence || entry.frame ? (
              <div className="mt-1 font-mono text-[10px] text-muted-foreground">
                {entry.globalSequence ? `global #${entry.globalSequence}` : ''}
                {entry.globalSequence && entry.frame ? ' · ' : ''}
                {entry.frame ? `frame ${entry.frame}` : ''}
              </div>
            ) : null}
          </div>
        ))}
      </div>
    </div>
  );
}

function TracePanel() {
  const { t } = useTranslation('workspace');
  const trace = useWorkspaceStore((state) => state.runtimeTrace);
  const lostRecordCount = useWorkspaceStore((state) => state.runtimeTraceLostRecordCount);
  const clearRuntimeTrace = useWorkspaceStore((state) => state.clearRuntimeTrace);
  const runtimeTraceClearHandler = useWorkspaceStore((state) => state.runtimeTraceClearHandler);
  const [kind, setKind] = useState<'all' | 'input-routing' | 'debugger-mutation' | 'generation'>(
    'all',
  );
  const [category, setCategory] = useState('all');
  const [query, setQuery] = useState('');
  const [frozen, setFrozen] = useState(false);
  const [frozenTrace, setFrozenTrace] = useState(trace);
  const [autoscroll, setAutoscroll] = useState(true);
  const listRef = useRef<HTMLDivElement | null>(null);
  const visibleTrace = frozen ? frozenTrace : trace;
  const categories = useMemo(
    () => [...new Set(visibleTrace.map((record) => record.category))].sort(),
    [visibleTrace],
  );
  const filteredTrace = useMemo(() => {
    const needle = query.trim().toLocaleLowerCase();
    return visibleTrace.filter((record) => {
      if (kind !== 'all' && record.kind !== kind) return false;
      if (category !== 'all' && record.category !== category) return false;
      if (!needle) return true;
      const input = record.input;
      return [
        record.kind,
        record.category,
        record.detail,
        input?.event,
        input?.gameplayBlockReason,
        input?.governingLayout,
        input?.rmluiHover?.context,
        input?.rmluiHover?.id,
        input?.rmluiFocus?.id,
        input?.worldHit,
        input?.worldHovered,
        input?.worldPressed,
        input?.worldTarget,
      ]
        .filter(Boolean)
        .join(' ')
        .toLocaleLowerCase()
        .includes(needle);
    });
  }, [category, kind, query, visibleTrace]);

  useEffect(() => {
    if (!autoscroll || frozen || !listRef.current) return;
    listRef.current.scrollTop = 0;
  }, [autoscroll, filteredTrace, frozen]);

  if (trace.length === 0 && !frozen) {
    return (
      <p className="p-3 text-xs text-muted-foreground">{t('bottomPanel.empty.previewTrace')}</p>
    );
  }

  return (
    <div className="space-y-2 p-2">
      <div className="flex flex-wrap items-center gap-2">
        <select
          aria-label={t('bottomPanel.trace.kindLabel')}
          className="h-7 rounded border bg-background px-2 text-xs"
          value={kind}
          onChange={(event) => setKind(event.target.value as typeof kind)}
        >
          <option value="all">{t('bottomPanel.trace.kinds.all')}</option>
          <option value="input-routing">{t('bottomPanel.trace.kinds.inputRouting')}</option>
          <option value="debugger-mutation">{t('bottomPanel.trace.kinds.debuggerMutation')}</option>
          <option value="generation">{t('bottomPanel.trace.kinds.generation')}</option>
        </select>
        <select
          aria-label={t('bottomPanel.trace.categoryLabel')}
          className="h-7 rounded border bg-background px-2 text-xs"
          value={category}
          onChange={(event) => setCategory(event.target.value)}
        >
          <option value="all">{t('bottomPanel.trace.categoriesAll')}</option>
          {categories.map((value) => (
            <option key={value} value={value}>
              {value}
            </option>
          ))}
        </select>
        <input
          aria-label={t('bottomPanel.trace.textFilterLabel')}
          className="h-7 min-w-40 flex-1 rounded border bg-background px-2 text-xs"
          placeholder={t('bottomPanel.trace.filterPlaceholder')}
          value={query}
          onChange={(event) => setQuery(event.target.value)}
        />
        <Button
          size="sm"
          variant={frozen ? 'secondary' : 'outline'}
          className="h-7"
          aria-pressed={frozen}
          onClick={() => {
            if (!frozen) setFrozenTrace(trace);
            setFrozen((value) => !value);
          }}
        >
          {frozen ? t('bottomPanel.trace.unfreeze') : t('bottomPanel.trace.freeze')}
        </Button>
        <Button
          size="sm"
          variant={autoscroll ? 'secondary' : 'outline'}
          className="h-7"
          aria-pressed={autoscroll}
          onClick={() => setAutoscroll((value) => !value)}
        >
          {t('bottomPanel.trace.autoscroll')}
        </Button>
        <Button
          size="sm"
          variant="outline"
          className="h-7"
          onClick={() => {
            clearRuntimeTrace();
            setFrozenTrace([]);
            void runtimeTraceClearHandler?.().catch(() => undefined);
          }}
        >
          {t('bottomPanel.trace.clear')}
        </Button>
      </div>
      {lostRecordCount ? (
        <div className="rounded border px-2 py-1 text-xs text-muted-foreground">
          {t(
            lostRecordCount === '1'
              ? 'bottomPanel.trace.historyGap_one'
              : 'bottomPanel.trace.historyGap_other',
            { count: lostRecordCount },
          )}
        </div>
      ) : null}
      {frozen ? (
        <div className="text-xs text-muted-foreground">{t('bottomPanel.trace.frozen')}</div>
      ) : null}
      <div ref={listRef} className="max-h-96 space-y-1 overflow-auto">
        {filteredTrace.length === 0 ? (
          <p className="px-1 py-2 text-xs text-muted-foreground">
            {t('bottomPanel.trace.noMatches')}
          </p>
        ) : null}
        {filteredTrace.map((record) => (
          <div
            key={`${record.firstSequence}:${record.sequence}`}
            className="rounded border bg-card/40 px-2 py-1.5 text-xs"
          >
            <div className="flex flex-wrap items-center gap-2">
              <Badge variant="outline">{record.kind}</Badge>
              <Badge variant="outline">{record.category}</Badge>
              <span className="font-mono text-[10px] text-muted-foreground">
                #{record.sequence} · global #{record.globalSequence}
              </span>
              {record.repeatCount > 1 ? (
                <span className="text-muted-foreground">×{record.repeatCount}</span>
              ) : null}
              <span className="font-medium">{record.input?.event ?? record.detail}</span>
            </div>
            {record.input ? (
              <div className="mt-1 space-y-0.5 font-mono text-[10px] text-muted-foreground">
                <div>
                  host={record.input.hostX ?? '—'},{record.input.hostY ?? '—'} → reference=
                  {record.input.referenceX ?? '—'},{record.input.referenceY ?? '—'}
                  {record.input.mouseButton !== null ? ` button=${record.input.mouseButton}` : ''}
                  {record.input.wheelX !== null || record.input.wheelY !== null
                    ? ` wheel=${record.input.wheelX ?? 0},${record.input.wheelY ?? 0}`
                    : ''}
                </div>
                <div>
                  RmlUi: consumed={String(record.input.runtimeUiConsumed)} wants-pointer=
                  {String(record.input.runtimeUiWantsPointer)} hover=
                  {record.input.rmluiHover
                    ? `${record.input.rmluiHover.context}:${record.input.rmluiHover.tag}#${record.input.rmluiHover.id || '—'} pointer-events=${record.input.rmluiHover.pointerEvents}`
                    : '—'}
                </div>
                <div>
                  gameplay: admitted={String(record.input.gameplayAdmitted)} block=
                  {record.input.gameplayBlockReason} layout={record.input.governingLayout ?? '—'} (
                  {record.input.governingLayoutMode})
                </div>
                <div>
                  world: evaluated={String(record.input.worldEvaluated)} hit=
                  {record.input.worldHit ?? '—'} hovered={record.input.worldHovered ?? '—'} pressed=
                  {record.input.worldPressed ?? '—'} target={record.input.worldTarget ?? '—'}
                </div>
                <div>
                  stage: evaluated={String(record.input.spatial.evaluated)} hit=
                  {record.input.spatial.hit
                    ? `${record.input.spatial.hit.node}/${record.input.spatial.hit.region}`
                    : '—'}{' '}
                  distance={record.input.spatial.hit?.rayDistance ?? '—'} panel=
                  {record.input.spatial.layoutSurfaceCandidate ?? '—'} consumed=
                  {String(record.input.spatial.layoutSurfaceConsumed)} routed=
                  {record.input.spatial.layoutSurfaceDocuments.join(', ') || '—'}
                </div>
              </div>
            ) : null}
            {record.debuggerMutation ? (
              <div className="mt-1 font-mono text-[10px] text-muted-foreground">
                debugger: {record.debuggerMutation.sourceFrontend} ·{' '}
                {record.debuggerMutation.operation}
              </div>
            ) : null}
          </div>
        ))}
      </div>
    </div>
  );
}

function CommandHistoryPanel() {
  const { t } = useTranslation('workspace');
  const history = useCommandStore((state) => state.history);
  const lastDiagnostics = useCommandStore((state) => state.lastDiagnostics);
  const projectDocument = useProjectStore((state) => state.document);
  const project = isAuthoringProjectView(projectDocument) ? projectDocument : null;
  const lastDiagnosticItems = useMemo(
    () =>
      lastDiagnostics.map((diagnostic) => ({
        severity: diagnostic.severity,
        message: diagnostic.message,
        path: diagnostic.path,
        category: diagnostic.commandType,
        target: project ? resolveProjectDiagnosticTarget(project, diagnostic.path) : null,
      })),
    [lastDiagnostics, project],
  );
  if (history.entries.length === 0 && lastDiagnostics.length === 0) {
    return (
      <p className="p-3 text-xs text-muted-foreground">{t('bottomPanel.empty.commandHistory')}</p>
    );
  }
  return (
    <div className="space-y-2 p-3">
      {lastDiagnostics.length > 0 ? (
        <div className="rounded border p-2 text-xs">
          <div className="mb-1 font-medium">{t('bottomPanel.lastCommandDiagnostics')}</div>
          <DiagnosticList items={lastDiagnosticItems} />
        </div>
      ) : null}
      {history.entries.map((entry, index) => (
        <div
          key={entry.id}
          className={`rounded border p-2 text-xs ${index === history.cursor ? 'bg-accent/50' : ''}`}
        >
          <div className="flex items-center gap-2">
            <Badge variant={index <= history.cursor ? 'default' : 'outline'}>{index}</Badge>
            <span className="font-medium">{entry.label}</span>
            <span className="font-mono text-[10px] text-muted-foreground">{entry.type}</span>
          </div>
          <div className="mt-1 truncate font-mono text-[10px] text-muted-foreground">
            {entry.affectedPaths.join(', ') || '/'}
          </div>
        </div>
      ))}
    </div>
  );
}

function PanelContent({ panelId }: { panelId: BottomPanelId }) {
  switch (panelId) {
    case 'problems':
      return <ProblemsPanel />;
    case 'background-tasks':
      return <BackgroundTasksPanel />;
    case 'output':
      return <OutputPanel />;
    case 'preview-events':
      return <RuntimeEventsPanel />;
    case 'preview-trace':
      return <TracePanel />;
    case 'preview-diagnostics':
      return <PreviewDiagnosticsPanel />;
    case 'test-playback':
      return <TestPlaybackPanel />;
    case 'references':
      return <ReferencesPanel />;
    case 'shader-compile':
      return <ShaderCompilePanel />;
    case 'package-export':
      return <PackageExportPanel />;
    case 'asset-performance':
      return <AssetPerformancePanel />;
    case 'command-history':
      return <CommandHistoryPanel />;
    case 'terminal':
      return <TerminalPanel />;
    case 'tooling':
      return <ToolingPanel />;
  }
}

export function BottomPanel() {
  const { t } = useTranslation('workspace');
  const visible = useBottomPanelStore((state) => state.visible);
  const activePanelId = useBottomPanelStore((state) => state.activePanelId);
  const setActivePanelId = useBottomPanelStore((state) => state.setActivePanelId);
  const setVisible = useBottomPanelStore((state) => state.setVisible);
  const toggleVisible = useBottomPanelStore((state) => state.toggleVisible);
  const diagnostics = useWorkspaceStore((state) => state.diagnostics);
  const backgroundSnapshot = useBackgroundProcessingStore((state) => state.snapshot);
  const backgroundPendingCount = backgroundSnapshot.activeCount + backgroundSnapshot.queuedCount;
  const actionableCount = useMemo(
    () => selectedRepairDiagnostics(diagnostics, 'all').length + backgroundSnapshot.failedCount,
    [diagnostics, backgroundSnapshot.failedCount],
  );
  const hasPlaybackReport = useWorkspaceStore((state) => state.lastPlaybackReport !== null);
  const hasRetainedPackageExport = useWorkspaceStore((state) => state.lastExportResult !== null);
  const hasProject = useProjectStore((state) => state.document !== null);
  const hasRepairCandidate = useCandidateRepairStore(
    (state) => Object.keys(state.entries).length > 0,
  );
  const projectInstanceId = useProjectStore((state) => state.projectInstanceId);
  const previousProjectInstanceId = useRef(projectInstanceId);
  const hasReferencesResult = useEntityUsagesStore((state) => state.result !== null);
  const packageExportRunning = usePackageExportStore((state) => state.running);
  const developerMode = usePreferencesStore((state) => state.developerMode);
  const hasPreviewTab = useWorkbenchStore((state) =>
    Object.values(state.tabsById).some((tab) => tab.resource?.kind === 'preview'),
  );
  const activeTabResourceKind = useWorkbenchStore((state) => {
    const group = state.groupsById[state.activeGroupId];
    const activeTabId = group?.activeTabId;
    return activeTabId ? (state.tabsById[activeTabId]?.resource?.kind ?? null) : null;
  });
  const hasPreviewDiagnostics = usePreviewManagerStore((state) => state.diagnosticOrder.length > 0);
  const availabilityContext = {
    hasProject,
    hasRepairCandidate,
    hasPreviewTab,
    hasPreviewDiagnostics,
    hasPlaybackReport,
    hasReferencesResult,
    hasPackageExport: packageExportRunning || hasRetainedPackageExport,
    developerMode,
    activeTabResourceKind,
  };
  const availablePanels = availableBottomPanelDefinitions(availabilityContext);
  const previewPanels = availablePanels.filter((panel) => panel.group === 'preview');
  const ordinaryPanels = availablePanels.filter((panel) => panel.group !== 'preview');
  const resolvedActivePanelId = resolveAvailableBottomPanelId(activePanelId, availabilityContext);
  const terminalAttention = useTerminalAttentionStore((state) => state.attentionBySession);
  const terminalHasUnread = terminalHasUnreadAttention(terminalAttention);
  const previewErrorCount = usePreviewManagerStore((state) =>
    state.diagnosticOrder.reduce(
      (count, id) => count + (state.diagnosticsById[id]?.severity === 'error' ? 1 : 0),
      0,
    ),
  );
  const terminalVisible = visible && resolvedActivePanelId === 'terminal';

  useEffect(() => {
    if (previousProjectInstanceId.current !== projectInstanceId) {
      useEntityUsagesStore.getState().clearUsages();
      previousProjectInstanceId.current = projectInstanceId;
    }
  }, [projectInstanceId]);

  useEffect(() => {
    if (!hasPreviewTab) {
      useWorkspaceStore.getState().clearRuntimeEvents();
      useWorkspaceStore.getState().clearRuntimeTrace();
    }
  }, [hasPreviewTab]);

  useEffect(() => {
    useTerminalAttentionStore.getState().setPanelVisible(terminalVisible);
  }, [terminalVisible]);

  useEffect(
    () =>
      window.noveltea.onTerminalEvent((event) => {
        if (event.kind !== 'attention') return;
        const newlyUnread = useTerminalAttentionStore
          .getState()
          .receiveAttention(event.sessionId, event.attention);
        if (newlyUnread && usePreferencesStore.getState().terminal.desktopNotifications) {
          void window.noveltea.showTerminalNotification({
            sessionId: event.sessionId,
            kind: event.attention.kind,
          });
        }
      }),
    [],
  );

  useEffect(
    () =>
      window.noveltea.onTerminalNotificationClick(({ sessionId }) => {
        const attentionStore = useTerminalAttentionStore.getState();
        attentionStore.acknowledgeSelectionChange(sessionId);
        attentionStore.setSelectedSessionId(sessionId);
        setActivePanelId('terminal');
        void selectWindowTerminalSession(sessionId);
      }),
    [setActivePanelId],
  );

  function selectPanel(panelId: BottomPanelId) {
    if (visible && resolvedActivePanelId === panelId) {
      setVisible(false);
      return;
    }
    setActivePanelId(panelId);
  }

  function renderPanelTab(panel: (typeof availablePanels)[number]) {
    const selected = resolvedActivePanelId === panel.id;
    const relevant = panel.isRelevant?.(availabilityContext) ?? false;
    return (
      <button
        key={panel.id}
        type="button"
        onClick={() => selectPanel(panel.id)}
        data-bottom-panel-tab={panel.id}
        data-relevant={relevant ? 'true' : 'false'}
        className={`h-full border-t px-2.5 text-xs transition-colors hover:bg-muted/70 hover:text-foreground ${
          relevant ? 'border-t-primary' : 'border-t-transparent'
        } ${selected ? 'bg-accent text-accent-foreground' : 'text-muted-foreground'}`}
      >
        {t(panel.labelKey)}
        {panel.id === 'problems' && actionableCount > 0 ? (
          <span
            className={`ml-1 rounded px-1 font-mono text-[10px] ${
              selected ? 'bg-background text-foreground' : 'bg-muted text-muted-foreground'
            }`}
          >
            {actionableCount}
          </span>
        ) : null}
        {panel.id === 'background-tasks' && backgroundPendingCount > 0 ? (
          <span
            className={`ml-1 rounded px-1 font-mono text-[10px] ${
              selected ? 'bg-background text-foreground' : 'bg-muted text-muted-foreground'
            }`}
          >
            {backgroundPendingCount}
          </span>
        ) : null}
        {panel.id === 'preview-diagnostics' && previewErrorCount > 0 ? (
          <span
            className="ml-1 rounded bg-destructive px-1 font-mono text-[10px] text-destructive-foreground"
            aria-label={`${previewErrorCount} preview error${previewErrorCount === 1 ? '' : 's'}`}
            data-preview-diagnostics-error-count
          >
            {previewErrorCount}
          </span>
        ) : null}
        {panel.id === 'terminal' && terminalHasUnread ? (
          <span
            className="ml-1 inline-block size-1.5 rounded-full bg-current align-middle"
            aria-label={t('terminal.needsAttention')}
            data-terminal-aggregate-unread
          />
        ) : null}
      </button>
    );
  }

  return (
    <div className="@container flex h-full min-h-0 flex-col border-t bg-background">
      <div className="flex h-8 shrink-0 items-center gap-0 border-b pr-2">
        {ordinaryPanels.slice(0, 3).map(renderPanelTab)}
        {previewPanels.length > 0 ? (
          <div
            className="relative flex h-full items-center gap-0"
            data-bottom-panel-group="preview"
          >
            {previewPanels.map(renderPanelTab)}
            <span
              className="pointer-events-none absolute inset-x-0 bottom-0 border-b border-border"
              aria-hidden="true"
              data-bottom-panel-group-line
            />
          </div>
        ) : null}
        {ordinaryPanels.slice(3).map(renderPanelTab)}
        <Button
          size="sm"
          variant="ghost"
          className="ml-auto h-7 w-7 p-0"
          onClick={toggleVisible}
          title={t('bottomPanel.toggle')}
        >
          {visible ? <ChevronDown className="h-4 w-4" /> : <ChevronUp className="h-4 w-4" />}
        </Button>
      </div>
      {visible && resolvedActivePanelId ? (
        <div
          data-bottom-panel-scroll
          className={`min-h-0 flex-1 ${resolvedActivePanelId === 'tooling' ? 'overflow-hidden' : 'overflow-auto'}`}
        >
          <PanelContent panelId={resolvedActivePanelId} />
        </div>
      ) : null}
    </div>
  );
}
