import { PreviewPlayerControls } from './PreviewPlayerControls';
import { useAssetProfilerStore } from '@/asset-profiler/asset-profiler-store';
import { localizationTrackingFingerprint } from '../../../shared/localization-source-tracking';
import { useAssetProfilerPolling } from '@/asset-profiler/use-asset-profiler-polling';
import { useCommandStore } from '@/commands/command-store';
import { projectEdits } from '@/commands/project-editing';
import {
  EnginePreview,
  sanitizePreviewFpsCap,
  type EnginePreviewControlsContext,
} from '@/components/engine-preview';
import { PanelResizeSeparator } from '@/components/resize-separator';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { SearchInput } from '@/components/ui/search-input';
import { Switch } from '@/components/ui/switch';
import { Tooltip, TooltipContent, TooltipProvider, TooltipTrigger } from '@/components/ui/tooltip';
import { localizedDiagnosticMessage } from '@/diagnostics/diagnostic-i18n';
import { resolveProjectDiagnosticTarget } from '@/diagnostics/diagnostic-navigation';
import { flushNativeProjectSources } from '@/project/project-source-store';
import { PRIMARY_PREVIEW_SESSION_ID } from '@/preview/preview-manager';
import { usePreviewManagerStore } from '@/preview/preview-manager-store';
import { useProjectStore } from '@/project/project-store';
import { MUTATION_SURFACE_ATTRIBUTIONS } from '@/project/save-unit-registry';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import {
  buildDefaultRecordTab,
  buildFullGamePreviewTab,
  buildTestDetailTabForRecord,
  type WorkbenchEditorProps,
} from '@/workbench/editor-registry';
import { usePendingInputStore } from '@/workbench/pending-input-store';
import { navigateToWorkbenchTarget } from '@/workbench/workbench-navigation';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import {
  useWorkbenchEditorTabState,
  useWorkbenchTabStateStore,
  type WorkbenchTabStatePayload,
} from '@/workbench/workbench-tab-state';
import { visualForCollection } from '@/workspace/collection-visuals';
import { buildCommandPaletteItems, filterSelectorItems } from '@/workspace/command-palette-search';
import { SearchSelectorDialog } from '@/workspace/SearchSelectorDialog';
import {
  AlertCircle,
  AlertTriangle,
  Binary,
  Braces,
  Bug,
  ChevronDown,
  Clipboard,
  Database,
  FastForward,
  FilePlus2,
  FolderOpen,
  Hash,
  List,
  MousePointer2,
  PackagePlus,
  RefreshCw,
  RotateCcw,
  Save,
  StepForward,
  Text,
  ToggleLeft,
  X,
} from 'lucide-react';
import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { useStore } from 'zustand';
import { createStore, type StoreApi } from 'zustand/vanilla';
import { Group, Panel as ResizePanel } from 'react-resizable-panels';
import {
  analyzeConcreteInteractionResolution,
  analyzeSubjectOffers,
  type ResolverSubjectSnapshot,
} from '../../../shared/interaction-resolver-analysis';
import type { DevtoolsSnapshot } from '../../../shared/preview-protocol';
import {
  DEFAULT_PLAY_VIDEO_READINESS_MODE,
  buildPlaceholderVideoTiming,
  isRuntimeDebugCheckpointSnapshot,
  RuntimeDebugCheckpointReadinessReason,
  type EnginePreviewAssetMemoryTarget,
  type PlayVideoReadinessMode,
  type PreviewInteractionSubject,
  type PreviewToEditorMessage,
  type RuntimeDebugCheckpointSnapshot,
  type RuntimeDebugEntityRef,
  type RuntimeDebugSnapshot,
  type RuntimeFastForwardResult,
} from '../../../shared/preview-protocol';
import {
  authoringCollectionMetadata,
  isAuthoringCollectionKey,
} from '../../../shared/project-schema/authoring-collections';
import {
  type AuthoringProject,
  type AuthoringRecordBase,
} from '../../../shared/project-schema/authoring-project';
import { isAuthoringProjectView } from '../../../shared/project-schema/authoring-project-view';
import { parseTestData } from '../../../shared/project-schema/authoring-tests';
import { isAudibleStageVideoAsset } from '../../../shared/project-schema/authoring-video';
import {
  parseVariableData,
  parseVariableValueText,
  variableValueToText,
} from '../../../shared/project-schema/authoring-variables';
import {
  assetMemoryProfileSchema,
  resolveAssetMemoryPolicy,
  type AssetMemoryProfile,
} from '../../../shared/project-schema/platform-export-contracts';
import {
  classifyProjectValidationDiagnostics,
  projectValidationBlocksBoundary,
  type ProjectValidationDiagnostic,
} from '../../../shared/project-schema/project-diagnostic-projection';
import {
  recordedTestDraftToTestData,
  type RecordedRuntimeInputKind,
} from '../../../shared/project-schema/recorded-test-draft';
import type { ShaderVariant } from '../../../shared/shader-variants';
import { DebugReportExportButton } from './DebugReportExportButton';
import { RmlUiDebuggerControls } from './RmlUiDebuggerControls';

type FullGamePreviewMode = 'debug' | 'recording';
type CompiledProjectFreshness = 'not-loaded' | 'fresh' | 'stale';
type RuntimeCommandFactory = () => Promise<void | RuntimeFastForwardResult>;

const CHECKPOINT_FAILURE_REASONS = new Set<number>([
  RuntimeDebugCheckpointReadinessReason.ReconstructibleStateInvalid,
  RuntimeDebugCheckpointReadinessReason.SaveProjectionFailed,
  RuntimeDebugCheckpointReadinessReason.SaveValidationFailed,
  RuntimeDebugCheckpointReadinessReason.SaveEncodingFailed,
]);

const FULL_GAME_PREVIEW_TAB_STATE_SCHEMA = 'noveltea.editor.tab-state.full-game-preview';

interface FullGamePreviewTabStatePayload {
  assetMemoryTarget: EnginePreviewAssetMemoryTarget;
  assetMemory: AssetMemoryProfile;
}

type FullGamePreviewTabState = WorkbenchTabStatePayload & {
  schema: typeof FULL_GAME_PREVIEW_TAB_STATE_SCHEMA;
  payload?: FullGamePreviewTabStatePayload;
};

function parseFullGamePreviewTabState(
  value: WorkbenchTabStatePayload,
): FullGamePreviewTabStatePayload | null {
  if (
    value.schema !== FULL_GAME_PREVIEW_TAB_STATE_SCHEMA ||
    typeof value.payload !== 'object' ||
    value.payload === null ||
    Array.isArray(value.payload)
  )
    return null;
  const payload = value.payload as Record<string, unknown>;
  if (!['desktop', 'android', 'web'].includes(String(payload.assetMemoryTarget))) return null;
  const assetMemory = assetMemoryProfileSchema.safeParse(payload.assetMemory);
  if (!assetMemory.success) return null;
  return {
    assetMemoryTarget: payload.assetMemoryTarget as EnginePreviewAssetMemoryTarget,
    assetMemory: assetMemory.data,
  };
}

function previewAssetMemorySelectionValue(selection: AssetMemoryProfile) {
  return selection.kind === 'builtin'
    ? `builtin:${selection.preset}`
    : `policy:${selection.policyId}`;
}

function previewAssetMemorySelectionFromValue(value: string): AssetMemoryProfile {
  if (value.startsWith('policy:'))
    return { kind: 'policy', policyId: value.slice('policy:'.length) };
  const preset = value.slice('builtin:'.length);
  return { kind: 'builtin', preset: preset === 'low' || preset === 'high' ? preset : 'balanced' };
}

interface RecordedRuntimeAction {
  id: string;
  kind: RecordedRuntimeInputKind;
  label: string;
  recordedAt: string;
  input: {
    type: RecordedRuntimeInputKind;
    edgeId?: string;
    optionId?: string;
    exitId?: string;
    subjects?: PreviewInteractionSubject[];
    subject?: PreviewInteractionSubject;
    verbId?: string;
    bindings?: Array<{ slotId: string; subject: PreviewInteractionSubject }>;
  };
}

interface RecorderTraceEvent {
  id: string;
  label: string;
  detail?: string;
  severity: RuntimeLogEntry['severity'];
  capturedAt: string;
}

interface RecordedTestDraft {
  mode: 'idle' | 'recording' | 'replaying' | 'failed';
  actions: RecordedRuntimeAction[];
  traceEvents: RecorderTraceEvent[];
  replayError?: string;
  savedTestId?: string;
  saveError?: string;
}

interface RuntimeCommandOptions {
  recordedAction?: RecordedRuntimeAction;
}

interface RuntimeLogEntry {
  id: string;
  label: string;
  detail?: string;
  severity: 'info' | 'warning' | 'error';
}

interface FullGamePreviewState {
  eventLog: RuntimeLogEntry[];
}

type RuntimeSnapshotStore = StoreApi<{ snapshot: RuntimeDebugSnapshot | null }>;

interface FullGamePreviewCompiledProjectState {
  loadedSourceFingerprint: string | null;
  currentSourceFingerprint: string | null;
  freshness: CompiledProjectFreshness;
}

function fallbackLabel(id: string | undefined, label: string | undefined) {
  return label || id || '—';
}

function recordFor(
  project: AuthoringProject | null,
  collection: keyof Pick<
    AuthoringProject,
    | 'variables'
    | 'rooms'
    | 'interactables'
    | 'verbs'
    | 'interactions'
    | 'maps'
    | 'dialogues'
    | 'scenes'
  >,
  id: string | undefined,
): AuthoringRecordBase | null {
  if (!project || !id) return null;
  return project[collection][id] ?? null;
}

function entityCollection(
  ref: RuntimeDebugEntityRef | undefined,
):
  | keyof Pick<
      AuthoringProject,
      | 'variables'
      | 'rooms'
      | 'interactables'
      | 'verbs'
      | 'interactions'
      | 'maps'
      | 'dialogues'
      | 'scenes'
    >
  | null {
  if (!ref) return null;
  if (
    ref.collection === 'variables' ||
    ref.collection === 'rooms' ||
    ref.collection === 'verbs' ||
    ref.collection === 'maps' ||
    ref.collection === 'dialogues' ||
    ref.collection === 'scenes'
  )
    return ref.collection;
  if (ref.collection === 'objects') return 'interactables';
  if (ref.collection === 'actions') return 'interactions';
  if (ref.type === 'variable') return 'variables';
  if (ref.type === 'room') return 'rooms';
  if (ref.type === 'object') return 'interactables';
  if (ref.type === 'verb') return 'verbs';
  if (ref.type === 'action') return 'interactions';
  if (ref.type === 'map') return 'maps';
  if (ref.type === 'dialogue') return 'dialogues';
  if (ref.type === 'scene') return 'scenes';
  return null;
}

function labelEntity(project: AuthoringProject | null, ref: RuntimeDebugEntityRef | undefined) {
  const collection = entityCollection(ref);
  const record = collection ? recordFor(project, collection, ref?.id) : null;
  return fallbackLabel(ref?.id, record?.label ?? ref?.label);
}

function labelById(
  project: AuthoringProject | null,
  collection: keyof Pick<
    AuthoringProject,
    'variables' | 'rooms' | 'interactables' | 'verbs' | 'interactions'
  >,
  id: string,
) {
  return fallbackLabel(id, recordFor(project, collection, id)?.label);
}

function stringifyValue(value: unknown) {
  if (value === undefined) return 'undefined';
  if (typeof value === 'string') return value;
  try {
    return JSON.stringify(value, null, 2);
  } catch {
    return 'Unserializable value';
  }
}

function addLogEntry(
  entries: RuntimeLogEntry[],
  entry: Omit<RuntimeLogEntry, 'id'>,
): RuntimeLogEntry[] {
  return [{ ...entry, id: `${Date.now()}-${entries.length}` }, ...entries].slice(0, 80);
}

function addTraceEvent(
  events: RecorderTraceEvent[],
  entry: Omit<RecorderTraceEvent, 'id' | 'capturedAt'>,
): RecorderTraceEvent[] {
  return [
    { ...entry, id: crypto.randomUUID(), capturedAt: new Date().toISOString() },
    ...events,
  ].slice(0, 120);
}

function fastForwardDetail(result: RuntimeFastForwardResult) {
  const parts = [
    `reason=${result.reason}`,
    `continues=${result.stepsApplied}`,
    `ticks=${result.ticksApplied}`,
  ];
  if (result.lastInput) parts.push(`last=${result.lastInput}`);
  if (result.diagnostic) parts.push(result.diagnostic);
  return parts.join(' · ');
}

function fastForwardSeverity(result: RuntimeFastForwardResult): RuntimeLogEntry['severity'] {
  if (result.reason === 'error') return 'error';
  if (result.reason === 'budget-exhausted' || result.reason === 'stabilization-limit')
    return 'warning';
  return 'info';
}

function previewMessageLabel(message: PreviewToEditorMessage): Omit<RuntimeLogEntry, 'id'> | null {
  if (message.type === 'runtime-debug-snapshot' && message.requestId) {
    return {
      label: 'Runtime snapshot refreshed',
      detail: message.snapshot.waiting.reason ?? message.snapshot.waiting.kind,
      severity: 'info',
    };
  }
  if (message.type === 'runtime-fast-forward-result') {
    return {
      label: 'Fast-forward stopped',
      detail: fastForwardDetail(message.result),
      severity: fastForwardSeverity(message.result),
    };
  }
  if (message.type === 'runtime-debug-event') {
    const detail = [
      message.event.kind,
      message.event.target?.id,
      `old=${stringifyValue(message.event.oldValue)}`,
      `new=${stringifyValue(message.event.newValue)}`,
    ]
      .filter(Boolean)
      .join(' · ');
    return {
      label: `Debug-only mutation: ${message.event.label}`,
      detail,
      severity: message.event.rejected ? 'warning' : 'info',
    };
  }
  if (message.type === 'preview-diagnostic') {
    return {
      label: message.diagnostic.message,
      detail: message.diagnostic.path,
      severity: message.diagnostic.severity,
    };
  }
  if (message.type === 'runtime-error') return { label: message.message, severity: 'error' };
  if (message.type === 'object-clicked')
    return { label: 'Object clicked', detail: message.objectId, severity: 'info' };
  if (message.type === 'preview-object-selected')
    return { label: 'Preview object selected', detail: message.objectId, severity: 'info' };
  if (message.type === 'preview-interacted')
    return { label: 'Preview interaction', detail: message.interaction, severity: 'info' };
  if (message.type === 'fps-counter') return null;
  if (message.type === 'command-result') return null;
  return null;
}

function subjectText(subject: PreviewInteractionSubject) {
  return subject.kind === 'feature'
    ? `feature:${subject.ownerKind}:${subject.ownerId}:${subject.featureId}`
    : `${subject.kind}:${subject.id}`;
}

function resolverSubject(subject: PreviewInteractionSubject): ResolverSubjectSnapshot {
  if (subject.kind === 'feature')
    return {
      kind: 'feature',
      identity: `${subject.ownerKind}:${subject.ownerId}#${subject.featureId}`,
    };
  return { kind: subject.kind, identity: subject.id };
}

function recordedActionLabel(action: RecordedRuntimeAction) {
  switch (action.kind) {
    case 'continue':
      return 'Continue';
    case 'dialogue-choice':
      return `Dialogue choice ${action.input.edgeId ?? '—'}`;
    case 'scene-choice':
      return `Scene choice ${action.input.optionId ?? '—'}`;
    case 'navigate':
      return `Navigate ${action.input.exitId ?? '—'}`;
    case 'select-subjects':
      return `Select ${action.input.subjects?.map(subjectText).join(', ') || 'subjects'}`;
    case 'primary-activate':
      return `Primary Activate ${action.input.subject ? subjectText(action.input.subject) : 'subject'}`;
    case 'open-verb-menu':
      return `Open Verb Menu ${action.input.subject ? subjectText(action.input.subject) : 'subject'}`;
    case 'clear-subject-selection':
      return 'Clear subject selection';
    case 'run-interaction':
      return `Run ${action.input.verbId ?? 'interaction'}`;
    default:
      return action.label;
  }
}

function createRecordedAction(
  kind: RecordedRuntimeInputKind,
  label: string,
  input: RecordedRuntimeAction['input'],
): RecordedRuntimeAction {
  return { id: crypto.randomUUID(), kind, label, input, recordedAt: new Date().toISOString() };
}

function normalizeTestId(value: string) {
  return value
    .trim()
    .toLowerCase()
    .replace(/[^a-z0-9-]+/g, '-')
    .replace(/^-+|-+$/g, '');
}

function nextRecordedTestId(project: AuthoringProject | null) {
  const base = 'recorded-test';
  if (!project?.tests[base]) return base;
  let index = 2;
  while (project.tests[`${base}-${index}`]) index += 1;
  return `${base}-${index}`;
}

async function compiledProjectDiagnosticEntries(
  project: AuthoringProject | null,
  recoveryFingerprint: unknown,
  projectSessionId: string | null,
  activeShaderVariant: ShaderVariant,
  videoQuality: 'editor' | 'export' = 'editor',
): Promise<{
  artifactHandle: string | null;
  sourceFingerprint: string | null;
  blockers: ProjectValidationDiagnostic[];
  entries: Omit<RuntimeLogEntry, 'id'>[];
  ok: boolean;
}> {
  if (!project) {
    return {
      ok: false,
      artifactHandle: null,
      sourceFingerprint: null,
      blockers: [],
      entries: [
        {
          label: 'No project is open',
          detail: 'Open or create a project before using the Play tab.',
          severity: 'warning',
        },
      ],
    };
  }
  if (projectSessionId) {
    const nativeMode = useCommandStore.getState().nativeWorkingRevision !== null;
    if (nativeMode) {
      try {
        await flushNativeProjectSources();
      } catch (error) {
        return {
          ok: false,
          artifactHandle: null,
          sourceFingerprint: null,
          blockers: [],
          entries: [
            {
              label: 'Native source staging failed',
              detail: error instanceof Error ? error.message : String(error),
              severity: 'error',
            },
          ],
        };
      }
    }
    const nativeRevision = useCommandStore.getState().nativeWorkingRevision;
    if (nativeRevision === null) throw new Error('Native Project session is required for Play.');
    const shared =
      videoQuality === 'export'
        ? await window.noveltea.nativeProjectPrepareRuntime(
            projectSessionId,
            nativeRevision,
            activeShaderVariant,
            project?.editor.previewLocale ?? null,
            'export',
          )
        : await window.noveltea.nativeProjectPrepareRuntime(
            projectSessionId,
            nativeRevision,
            activeShaderVariant,
            project?.editor.previewLocale ?? null,
          );
    if (shared.status === 'prepared') {
      const diagnostics = classifyProjectValidationDiagnostics(shared.diagnostics, {
        producer: 'runtime-export',
      });
      return {
        ok: true,
        artifactHandle: shared.artifactHandle,
        sourceFingerprint:
          recoveryFingerprint &&
          typeof recoveryFingerprint === 'object' &&
          Object.keys(recoveryFingerprint).length > 0
            ? `${shared.sourceFingerprint}:pending:${localizationTrackingFingerprint(JSON.stringify(recoveryFingerprint))}`
            : shared.sourceFingerprint,
        blockers: diagnostics.filter((diagnostic) =>
          projectValidationBlocksBoundary(diagnostic, 'runtime-package'),
        ),
        entries: diagnostics.slice(0, 6).map((diagnostic) => ({
          label: diagnostic.message,
          detail: diagnostic.path,
          severity: diagnostic.severity,
        })),
      };
    }
    if (shared.status === 'blocked') {
      const blockers = shared.diagnostics.filter((diagnostic) =>
        projectValidationBlocksBoundary(diagnostic, 'runtime-package'),
      );
      const blockerSet = new Set(blockers);
      const ordered = [
        ...blockers,
        ...shared.diagnostics.filter((diagnostic) => !blockerSet.has(diagnostic)),
      ];
      return {
        ok: false,
        artifactHandle: null,
        sourceFingerprint: null,
        blockers,
        entries: ordered.slice(0, 6).map((diagnostic) => ({
          label: diagnostic.message,
          detail: diagnostic.path,
          severity: diagnostic.severity,
        })),
      };
    }
  }

  return {
    ok: false,
    artifactHandle: null,
    sourceFingerprint: null,
    blockers: [],
    entries: [
      { label: 'Native runtime preparation unavailable or cancelled', severity: 'error' as const },
    ],
  };
}

function executeRecordedAction(
  action: RecordedRuntimeAction,
  context: EnginePreviewControlsContext,
) {
  switch (action.input.type) {
    case 'continue':
      return context.controller.continueRuntime();
    case 'dialogue-choice':
      return context.controller.selectDialogueChoice(action.input.edgeId ?? '');
    case 'scene-choice':
      return context.controller.selectSceneChoice(action.input.optionId ?? '');
    case 'navigate':
      return context.controller.navigateRuntime(action.input.exitId ?? '');
    case 'select-subjects':
      return context.controller.selectRuntimeSubjects(action.input.subjects ?? []);
    case 'primary-activate':
      return action.input.subject
        ? context.controller.primaryActivateRuntimeSubject(action.input.subject)
        : Promise.resolve();
    case 'open-verb-menu':
      return action.input.subject
        ? context.controller.openRuntimeVerbMenu(action.input.subject)
        : Promise.resolve();
    case 'clear-subject-selection':
      return context.controller.clearRuntimeSubjectSelection();
    case 'run-interaction':
      return context.controller.runRuntimeInteraction(
        action.input.verbId ?? '',
        action.input.bindings ?? [],
      );
  }
}

function InfoRow({
  label,
  value,
}: {
  label: string;
  value: string | number | boolean | undefined | null;
}) {
  return (
    <div className="flex items-start justify-between gap-3 text-xs">
      <span className="text-muted-foreground">{label}</span>
      <span className="max-w-40 truncate text-right font-medium">
        {value === undefined || value === null || value === '' ? '—' : String(value)}
      </span>
    </div>
  );
}

function Panel({
  title,
  icon,
  summary,
  defaultOpen = false,
  children,
}: {
  title: string;
  icon?: React.ReactNode;
  summary?: React.ReactNode;
  defaultOpen?: boolean;
  children: React.ReactNode;
}) {
  const [open, setOpen] = useState(defaultOpen);
  return (
    <section className="border-b">
      <button
        type="button"
        className="flex h-9 w-full items-center gap-2 px-3 text-left hover:bg-muted/40"
        onClick={() => setOpen((value) => !value)}
        aria-expanded={open}
      >
        <span className="text-muted-foreground">{icon}</span>
        <span className="min-w-0 flex-1 truncate text-xs font-medium">{title}</span>
        {summary ? (
          <span className="truncate text-[11px] text-muted-foreground">{summary}</span>
        ) : null}
        <ChevronDown
          className={`h-3.5 w-3.5 shrink-0 text-muted-foreground transition-transform ${open ? '' : '-rotate-90'}`}
        />
      </button>
      {open ? <div className="space-y-2 px-3 pb-3">{children}</div> : null}
    </section>
  );
}

function RuntimeSummaryPanel({ snapshot }: { snapshot: RuntimeDebugSnapshot | null }) {
  return (
    <Panel
      title="Runtime"
      icon={<Bug className="h-3.5 w-3.5" />}
      summary={
        snapshot
          ? `${snapshot.running ? 'Running' : 'Stopped'} · ${snapshot.waiting.kind}`
          : 'No snapshot'
      }
      defaultOpen
    >
      <div className="flex flex-wrap gap-1">
        <Badge variant={snapshot?.loaded ? 'default' : 'secondary'}>
          {snapshot?.loaded ? 'Loaded' : 'Unloaded'}
        </Badge>
        <Badge variant={snapshot?.running ? 'default' : 'secondary'}>
          {snapshot?.running ? 'Running' : 'Stopped'}
        </Badge>
        <Badge variant={snapshot?.waiting.kind === 'error' ? 'destructive' : 'outline'}>
          {snapshot?.waiting.kind ?? 'No snapshot'}
        </Badge>
      </div>
      <div className="space-y-1">
        <InfoRow label="Waiting reason" value={snapshot?.waiting.reason} />
        <InfoRow
          label="Publication"
          value={snapshot ? `${snapshot.publication.revision}` : undefined}
        />
        <InfoRow
          label="Presentation"
          value={snapshot ? `${snapshot.publication.presentationRevision}` : undefined}
        />
        <InfoRow
          label="Desired state"
          value={
            snapshot
              ? `${snapshot.publication.actorCount} actors · ${snapshot.publication.layoutCount} layouts · ${snapshot.publication.desiredAudioCount} audio`
              : undefined
          }
        />
      </div>
    </Panel>
  );
}

function DevtoolsInputPanel({ snapshot }: { snapshot: DevtoolsSnapshot | null }) {
  const { t } = useTranslation('workspace');
  const input = snapshot?.input;
  const host = snapshot?.host;
  return (
    <Panel
      title={t('devtoolsInspector.input.title')}
      icon={<MousePointer2 className="h-3.5 w-3.5" />}
      summary={
        input
          ? t(
              input.gameplayAdmitted
                ? 'devtoolsInspector.input.summaryAdmitted'
                : 'devtoolsInspector.input.summaryBlocked',
              {
                event: input.lastEvent || t('devtoolsInspector.common.noEvent'),
                reason: input.gameplayBlockReason,
              },
            )
          : t('devtoolsInspector.common.noSnapshot')
      }
      defaultOpen
    >
      <div className="space-y-1">
        <InfoRow
          label={t('devtoolsInspector.input.pointer')}
          value={
            input?.pointerValid
              ? `${input.referenceX}, ${input.referenceY}`
              : t('devtoolsInspector.common.outside')
          }
        />
        <InfoRow
          label={t('devtoolsInspector.input.developerUi')}
          value={
            input
              ? t(
                  input.debugProcessed
                    ? input.debugConsumed
                      ? 'devtoolsInspector.input.developerProcessedConsumed'
                      : 'devtoolsInspector.input.developerProcessed'
                    : 'devtoolsInspector.input.developerSkipped',
                )
              : undefined
          }
        />
        <InfoRow
          label={t('devtoolsInspector.input.rmlui')}
          value={
            input
              ? t(
                  !input.runtimeUiProcessed
                    ? 'devtoolsInspector.input.rmluiSkipped'
                    : input.runtimeUiConsumed && input.runtimeUiWantsPointer
                      ? 'devtoolsInspector.input.rmluiProcessedConsumedPointer'
                      : input.runtimeUiConsumed
                        ? 'devtoolsInspector.input.rmluiProcessedConsumed'
                        : input.runtimeUiWantsPointer
                          ? 'devtoolsInspector.input.rmluiProcessedPointer'
                          : 'devtoolsInspector.input.rmluiProcessed',
                )
              : undefined
          }
        />
        <InfoRow
          label={t('devtoolsInspector.input.gameplay')}
          value={
            input
              ? input.gameplayAdmitted
                ? t('devtoolsInspector.input.gameplayAdmitted')
                : t('devtoolsInspector.input.gameplayBlocked', {
                    reason: input.gameplayBlockReason,
                  })
              : undefined
          }
        />
        <InfoRow
          label={t('devtoolsInspector.input.governingLayout')}
          value={
            input?.governingLayout
              ? `${input.governingLayout} (${input.governingLayoutMode})`
              : input?.governingLayoutMode
          }
        />
        <InfoRow
          label={t('devtoolsInspector.input.host')}
          value={host ? `${host.platform} · ${host.renderer}` : undefined}
        />
      </div>
    </Panel>
  );
}

function DevtoolsRmlUiPanel({ snapshot }: { snapshot: DevtoolsSnapshot | null }) {
  const { t } = useTranslation('workspace');
  const contexts = snapshot?.rmlui ?? [];
  return (
    <Panel
      title={t('devtoolsInspector.rmlui.title')}
      icon={<Braces className="h-3.5 w-3.5" />}
      summary={t('devtoolsInspector.rmlui.contextCount', { count: contexts.length })}
    >
      {contexts.length === 0 ? (
        <div className="text-xs text-muted-foreground">{t('devtoolsInspector.rmlui.none')}</div>
      ) : null}
      {contexts.map((context) => (
        <div key={context.lifecycleIdentity} className="rounded-md border p-2 text-xs">
          <div className="flex flex-wrap items-center gap-1">
            <span className="font-medium">{context.label}</span>
            <Badge variant="outline">{context.plane}</Badge>
            <Badge variant={context.recentEventConsumed ? 'secondary' : 'outline'}>
              {context.recentEventConsumed
                ? t('devtoolsInspector.rmlui.consumedLastEvent')
                : context.recentEventProcessed
                  ? t('devtoolsInspector.rmlui.processedLastEvent')
                  : t('devtoolsInspector.rmlui.notReached')}
            </Badge>
          </div>
          <div className="mt-1 space-y-1">
            <InfoRow
              label={t('devtoolsInspector.rmlui.lifecycle')}
              value={context.lifecycleIdentity}
            />
            <InfoRow
              label={t('devtoolsInspector.rmlui.input')}
              value={`${context.inputMode} · ${context.owner}`}
            />
            <InfoRow label={t('devtoolsInspector.rmlui.scaleDomain')} value={context.scaleDomain} />
            <InfoRow
              label={t('devtoolsInspector.rmlui.contextSize')}
              value={t('devtoolsInspector.rmlui.contextSizeValue', {
                width: context.width,
                height: context.height,
                mediaWidth: context.mediaQueryWidth,
                mediaHeight: context.mediaQueryHeight,
              })}
            />
            <InfoRow
              label={t('devtoolsInspector.rmlui.scale')}
              value={t('devtoolsInspector.rmlui.scaleValue', {
                uiScale: context.requestedUiScale,
                textScale: context.textScaleFactor,
                rasterX: context.uiRasterScaleX,
                rasterY: context.uiRasterScaleY,
              })}
            />
            <InfoRow
              label={t('devtoolsInspector.rmlui.hover')}
              value={
                context.hover
                  ? `${context.hover.documentId || t('devtoolsInspector.common.unknown')} · ${context.hover.tag}#${context.hover.id || '—'} · pointer-events=${context.hover.pointerEvents}`
                  : undefined
              }
            />
            <InfoRow
              label={t('devtoolsInspector.rmlui.focus')}
              value={
                context.focus
                  ? `${context.focus.documentId || t('devtoolsInspector.common.unknown')} · ${context.focus.tag}#${context.focus.id || '—'}`
                  : undefined
              }
            />
          </div>
        </div>
      ))}
    </Panel>
  );
}

function DevtoolsStagePanel({ snapshot }: { snapshot: DevtoolsSnapshot | null }) {
  const { t } = useTranslation('workspace');
  const world = snapshot?.stage;
  const hotspots = world?.hotspots ?? [];
  const active = hotspots.filter(
    (hotspot) => hotspot.hovered || hotspot.pressed || hotspot.underPointer,
  );
  const inactive = hotspots.filter(
    (hotspot) => !hotspot.hovered && !hotspot.pressed && !hotspot.underPointer,
  );
  const renderHotspot = (hotspot: (typeof hotspots)[number]) => (
    <div key={hotspot.identity} className="rounded-md border p-2 text-xs">
      <div className="flex flex-wrap items-center gap-1">
        <span className="font-medium">{hotspot.label || hotspot.identity}</span>
        {hotspot.underPointer ? <Badge>{t('devtoolsInspector.world.underPointer')}</Badge> : null}
        {hotspot.hovered ? <Badge>{t('devtoolsInspector.world.hovered')}</Badge> : null}
        {hotspot.pressed ? (
          <Badge variant="secondary">{t('devtoolsInspector.world.pressed')}</Badge>
        ) : null}
        {!hotspot.conditionEligible ? (
          <Badge variant="outline">{t('devtoolsInspector.world.ineligible')}</Badge>
        ) : null}
        {!hotspot.targetAvailable ? (
          <Badge variant="outline">{t('devtoolsInspector.world.targetUnavailable')}</Badge>
        ) : null}
        {!hotspot.preparedHitTarget ? (
          <Badge variant="outline">{t('devtoolsInspector.world.noPreparedHitTarget')}</Badge>
        ) : null}
      </div>
      <div className="mt-1 space-y-1">
        <InfoRow label={t('devtoolsInspector.world.identity')} value={hotspot.identity} />
        <InfoRow label={t('devtoolsInspector.world.target')} value={hotspot.target} />
        <InfoRow label={t('devtoolsInspector.world.highlight')} value={hotspot.highlight} />
        <InfoRow label={t('devtoolsInspector.world.cursor')} value={hotspot.cursor} />
        <InfoRow
          label={t('devtoolsInspector.world.hitShape')}
          value={
            hotspot.hitShape === 'rect' && hotspot.hitShapeX !== null
              ? `${hotspot.hitShape} ${hotspot.hitShapeX}, ${hotspot.hitShapeY} · ${hotspot.hitShapeWidth}×${hotspot.hitShapeHeight}`
              : hotspot.hitShape
          }
        />
        <InfoRow
          label={t('devtoolsInspector.world.hitBounds')}
          value={
            hotspot.hitBoundsX !== null
              ? `${hotspot.hitBoundsX}, ${hotspot.hitBoundsY} · ${hotspot.hitBoundsWidth}×${hotspot.hitBoundsHeight}`
              : undefined
          }
        />
        <InfoRow label={t('devtoolsInspector.world.hitTestOrder')} value={hotspot.hitTestOrder} />
        <InfoRow label={t('devtoolsInspector.world.inputOrder')} value={hotspot.inputOrder} />
      </div>
    </div>
  );
  return (
    <Panel
      title={t('devtoolsInspector.world.title')}
      icon={<MousePointer2 className="h-3.5 w-3.5" />}
      summary={
        world
          ? t(
              world.captureActive
                ? 'devtoolsInspector.world.summaryCaptured'
                : 'devtoolsInspector.world.summary',
              {
                active: active.length,
                total: hotspots.length,
              },
            )
          : t('devtoolsInspector.common.noSnapshot')
      }
      defaultOpen
    >
      <div className="space-y-1">
        <InfoRow label={t('devtoolsInspector.world.underPointer')} value={world?.underPointer} />
        <InfoRow label={t('devtoolsInspector.world.hovered')} value={world?.hovered} />
        <InfoRow label={t('devtoolsInspector.world.pressed')} value={world?.pressed} />
      </div>
      {world?.hit ? (
        <div className="space-y-1 font-mono text-xs">
          <InfoRow
            label={t('devtoolsInspector.world.spatialHit')}
            value={`${world.hit.node}/${world.hit.region}`}
          />
          <InfoRow
            label={t('devtoolsInspector.world.localPosition')}
            value={world.hit.localPosition.join(', ')}
          />
          <InfoRow
            label={t('devtoolsInspector.world.worldPosition')}
            value={world.hit.worldPosition.join(', ')}
          />
          <InfoRow label={t('devtoolsInspector.world.rayDistance')} value={world.hit.rayDistance} />
          <InfoRow label="UV" value={world.hit.uv?.join(', ')} />
          <InfoRow
            label={t('devtoolsInspector.world.surfaceNormal')}
            value={world.hit.surfaceNormal?.join(', ')}
          />
        </div>
      ) : null}
      {world && world.nodes.length > 0 ? (
        <details open className="text-xs">
          <summary className="cursor-pointer">
            {t('devtoolsInspector.world.nodes', { count: world.nodes.length })}
          </summary>
          <div className="mt-1 space-y-1">
            {world.nodes.map((node) => (
              <details key={node.occurrence} className="rounded-md border p-2">
                <summary className="cursor-pointer break-all">
                  {node.authored.record}/{node.authored.path.join('/')} · #{node.occurrence}
                  {node.transient ? ' · transient' : ''}
                  {node.controllerState ? ` · ${node.controllerState}` : ''}
                  {node.parent ? ` ← #${node.parent}` : ''}
                </summary>
                <div className="mt-1 space-y-1 break-all">
                  {node.controllerFault && (
                    <p className="text-destructive">{node.controllerFault}</p>
                  )}
                  <InfoRow
                    label={t('devtoolsInspector.world.identity')}
                    value={JSON.stringify(node.key)}
                  />
                  <InfoRow
                    label={t('devtoolsInspector.world.attachments')}
                    value={node.attachments.join(', ')}
                  />
                  <InfoRow
                    label={t('devtoolsInspector.world.visible')}
                    value={String(node.visible)}
                  />
                </div>
              </details>
            ))}
          </div>
        </details>
      ) : null}
      {world && world.outputs.length > 0 ? (
        <details open className="text-xs">
          <summary className="cursor-pointer">
            {t('devtoolsInspector.world.outputs', { count: world.outputs.length })}
          </summary>
          <div className="mt-1 space-y-1">
            {world.outputs.map((output, index) => (
              <details key={`${output.camera}:${index}`} className="rounded-md border p-2">
                <summary className="cursor-pointer">
                  #{output.camera} · {output.projection} · {output.viewport.join(', ')}
                </summary>
                <div className="mt-1 space-y-1 break-all">
                  <InfoRow label={t('devtoolsInspector.world.surface')} value={output.surface} />
                  <InfoRow
                    label={t('devtoolsInspector.world.admitsInput')}
                    value={String(output.admitsInput)}
                  />
                  {output.transforms.map((transform) => (
                    <InfoRow
                      key={transform.occurrence}
                      label={`#${transform.occurrence}`}
                      value={transform.world.map((entry) => Number(entry.toFixed(4))).join(', ')}
                    />
                  ))}
                </div>
              </details>
            ))}
          </div>
        </details>
      ) : null}
      {active.map(renderHotspot)}
      {inactive.length > 0 ? (
        <details className="rounded-md border p-2 text-xs">
          <summary className="cursor-pointer text-muted-foreground">
            {t('devtoolsInspector.world.allOther', { count: inactive.length })}
          </summary>
          <div className="mt-2 space-y-1">{inactive.map(renderHotspot)}</div>
        </details>
      ) : null}
    </Panel>
  );
}

function RuntimeEntityButton({
  entity,
  project,
  label,
}: {
  entity: RuntimeDebugEntityRef | null | undefined;
  project: AuthoringProject | null;
  label: string;
}) {
  if (!entity || !isAuthoringCollectionKey(entity.collection)) return null;
  const metadata = authoringCollectionMetadata[entity.collection];
  const visual = visualForCollection(entity.collection);
  const Icon = visual.icon;
  const title = labelEntity(project, entity);
  const tab = buildDefaultRecordTab({
    id: `${entity.collection}:${entity.id}`,
    label: title,
    type: metadata.nodeType,
    collection: entity.collection,
    entityId: entity.id,
  });
  if (!tab) return null;
  return (
    <Button
      size="sm"
      variant="ghost"
      className="h-7 max-w-44 gap-1.5 px-2"
      onClick={() => navigateToWorkbenchTarget({ tab })}
      title={`${label}: ${title}`}
    >
      <Icon className={`h-3.5 w-3.5 shrink-0 ${visual.colorClassName}`} />
      <span className="truncate">{title}</span>
    </Button>
  );
}

function ResolverAnalysisPanel({
  snapshot,
  project,
}: {
  snapshot: RuntimeDebugSnapshot | null;
  project: AuthoringProject | null;
}) {
  const inputs = snapshot?.availableInputs;
  const selected = inputs?.selectedSubjects ?? [];
  const variables = (snapshot?.variables ?? []).map((variable) => ({
    id: variable.id,
    value: variable.value,
  }));
  const subject = selected[0] ? resolverSubject(selected[0]) : null;
  const offers = project && subject ? analyzeSubjectOffers(project, subject, variables) : [];
  const liveOfferEntries = inputs?.verbOffers ?? [];
  const liveOffers = new Set(liveOfferEntries.map((offer) => offer.verbId));
  const livePrimary = liveOfferEntries.filter((offer) => offer.primary);
  const resolutions =
    project && inputs
      ? inputs.actions
          .filter(
            (action) =>
              action.selectedCount === action.bindingOrder.length &&
              action.bindingOrder.length <= inputs.selectedSubjects.length,
          )
          .map((action) => ({
            action,
            analysis: analyzeConcreteInteractionResolution(
              project,
              action.verbId,
              action.bindingOrder.map((slotId, index) => ({
                slotId,
                subject: resolverSubject(inputs.selectedSubjects[index]!),
              })),
              variables,
            ),
          }))
      : [];
  return (
    <Panel
      title="Interaction resolver"
      icon={<Binary className="h-3.5 w-3.5" />}
      summary={subject ? subjectText(selected[0]!) : 'Select a subject'}
      defaultOpen={false}
    >
      {!project || !subject ? (
        <div className="text-xs text-muted-foreground">
          Select or open the Verb menu for a subject to inspect Offer discovery in this live state.
        </div>
      ) : (
        <div className="space-y-3 text-xs">
          <div className="flex flex-wrap items-center gap-2">
            <span>
              <span className="font-medium">Subject:</span> {subjectText(selected[0]!)}
            </span>
            <Badge variant={livePrimary.length > 1 ? 'destructive' : 'outline'}>
              {livePrimary.length > 1
                ? `Primary ambiguous (${livePrimary.length})`
                : livePrimary.length === 1 &&
                    livePrimary[0]!.bindingOrder.length === 1 &&
                    livePrimary[0]!.bindingOrder[0] === livePrimary[0]!.slotId
                  ? `Primary executable: ${labelById(project, 'verbs', livePrimary[0]!.verbId)}`
                  : livePrimary.length === 1
                    ? 'Primary requires menu completion'
                    : 'No live primary Offer'}
            </Badge>
          </div>
          {offers
            .filter((entry) => entry.candidates.length > 0 || liveOffers.has(entry.verbId))
            .map((entry) => (
              <div className="rounded border p-2" key={entry.verbId}>
                <div className="flex flex-wrap items-center gap-2">
                  <span className="font-medium">{labelById(project, 'verbs', entry.verbId)}</span>
                  <Badge variant={liveOffers.has(entry.verbId) ? 'default' : 'outline'}>
                    {liveOffers.has(entry.verbId) ? 'Live Offer' : 'No live Offer'}
                  </Badge>
                  <Badge variant="secondary">{entry.primaryStatus}</Badge>
                  {entry.availability === 'unknown' && (
                    <Badge variant="secondary">Availability ?</Badge>
                  )}
                </div>
                <div className="mt-1 space-y-1 text-muted-foreground">
                  {entry.candidates.map((candidate) => (
                    <div key={candidate.sourceId}>
                      <code>{candidate.sourceId}</code> · tier {candidate.specificity.tier}
                      {candidate.specificity.detail ? `.${candidate.specificity.detail}` : ''} ·
                      rank {candidate.rank} · condition {candidate.condition}
                      {candidate.sourceId === entry.winner?.sourceId
                        ? entry.winnerStatus === 'yes'
                          ? ' · winner'
                          : entry.winnerStatus === 'unknown'
                            ? ' · conditional winner'
                            : ' · structural winner suppressed by condition/availability'
                        : candidate.shadowedBy
                          ? ` · shadowed by ${candidate.shadowedBy}`
                          : ''}
                    </div>
                  ))}
                </div>
              </div>
            ))}
          {resolutions.map(({ action, analysis }) => (
            <div className="rounded border p-2" key={`resolution:${action.verbId}`}>
              <div className="flex flex-wrap items-center gap-2">
                <span className="font-medium">
                  Resolve {labelById(project, 'verbs', action.verbId)}
                </span>
                <Badge variant={analysis.ambiguity.length ? 'destructive' : 'outline'}>
                  {analysis.winner
                    ? `Winner ${analysis.winner}`
                    : analysis.ambiguity.length
                      ? 'Ambiguous'
                      : analysis.fallback === 'conditional'
                        ? 'Conditional'
                        : 'Verb default'}
                </Badge>
                {analysis.uncertainty && <Badge variant="secondary">Runtime-dependent</Badge>}
              </div>
              <div className="mt-1 space-y-1 text-muted-foreground">
                {analysis.candidates.map((candidate) => (
                  <div key={`${candidate.interactionId}:${candidate.ruleId}`}>
                    <code>
                      {candidate.interactionId}:{candidate.ruleId}
                    </code>{' '}
                    · tier {candidate.tier ?? 'shadowed'} · priority {candidate.priority} · match{' '}
                    {candidate.match} · Guard {candidate.guard} · {candidate.status}
                    {candidate.shadowedBy ? ` by ${candidate.shadowedBy}` : ''}
                  </div>
                ))}
                {analysis.ambiguity.length > 0 && (
                  <div>Equal-ranked conflict: {analysis.ambiguity.join(', ')}</div>
                )}
                <div>
                  Fallback: {analysis.fallback}. An unhandled rule falls through to the Verb
                  default, then Project undefined-Interaction behavior when configured.
                </div>
              </div>
            </div>
          ))}
          {offers.every(
            (entry) => entry.candidates.length === 0 && !liveOffers.has(entry.verbId),
          ) &&
            resolutions.length === 0 && (
              <div className="text-muted-foreground">No matching Offers or complete commands.</div>
            )}
          <div className="text-muted-foreground">
            Live Offer and primary-status badges come from the native runtime snapshot. Complete
            command tiers, Guards, ambiguity, and fallback appear once every Verb slot is selected.
            Lua predicates and facts unavailable to static tooling remain conditional rather than
            being guessed.
          </div>
        </div>
      )}
    </Panel>
  );
}

function InputAvailabilityPanel({
  snapshot,
  project,
  controlsContext,
  onCommand,
}: {
  snapshot: RuntimeDebugSnapshot | null;
  project: AuthoringProject | null;
  controlsContext: EnginePreviewControlsContext | null;
  onCommand: (
    command: RuntimeCommandFactory,
    label: string,
    options?: RuntimeCommandOptions,
  ) => void;
}) {
  const controller = controlsContext?.controller ?? null;
  const inputs = snapshot?.availableInputs;
  const semanticTargets = inputs?.clickableTargets ?? [];
  return (
    <Panel
      title="Player input"
      icon={<StepForward className="h-3.5 w-3.5" />}
      summary={
        inputs
          ? `${inputs.choices.length + inputs.navigation.length + inputs.actions.length + semanticTargets.length + (inputs.continue ? 1 : 0)} available`
          : 'None'
      }
      defaultOpen
    >
      {inputs?.choices.map((option) => (
        <Button
          key={`${option.kind}:${option.id}`}
          size="sm"
          variant="outline"
          className="w-full justify-start"
          disabled={!option.enabled || !controller}
          onClick={() =>
            controller &&
            onCommand(
              () =>
                option.kind === 'dialogue'
                  ? controller.selectDialogueChoice(option.id)
                  : controller.selectSceneChoice(option.id),
              `${option.kind === 'dialogue' ? 'Dialogue' : 'Scene'} choice ${option.id} sent`,
              {
                recordedAction:
                  option.kind === 'dialogue'
                    ? createRecordedAction('dialogue-choice', option.label, {
                        type: 'dialogue-choice',
                        edgeId: option.id,
                      })
                    : createRecordedAction('scene-choice', option.label, {
                        type: 'scene-choice',
                        optionId: option.id,
                      }),
              },
            )
          }
        >
          {option.kind === 'dialogue' ? 'Dialogue' : 'Scene'} choice {option.id}: {option.label}
        </Button>
      ))}
      {inputs?.navigation.map((direction) => (
        <Button
          key={direction.exitId}
          size="sm"
          variant="outline"
          className="w-full justify-start"
          disabled={!direction.enabled || !controller}
          onClick={() =>
            controller &&
            onCommand(
              () => controller.navigateRuntime(direction.exitId),
              `Navigate ${direction.label} sent`,
              {
                recordedAction: createRecordedAction('navigate', direction.label, {
                  type: 'navigate',
                  exitId: direction.exitId,
                }),
              },
            )
          }
        >
          Navigate {direction.label}
        </Button>
      ))}
      {inputs?.actions.map((action) => (
        <Button
          key={action.verbId}
          size="sm"
          variant="outline"
          className="w-full justify-start"
          disabled={!action.enabled || !controller}
          onClick={() =>
            controller &&
            onCommand(
              () =>
                controller.runRuntimeInteraction(
                  action.verbId,
                  action.bindingOrder.map((slotId, index) => ({
                    slotId,
                    subject: inputs.selectedSubjects[index]!,
                  })),
                ),
              `Interaction ${action.verbId} sent`,
              {
                recordedAction: createRecordedAction(
                  'run-interaction',
                  action.label || action.verbId,
                  {
                    type: 'run-interaction',
                    verbId: action.verbId,
                    bindings: action.bindingOrder.map((slotId, index) => ({
                      slotId,
                      subject: inputs.selectedSubjects[index]!,
                    })),
                  },
                ),
              },
            )
          }
        >
          {labelById(project, 'verbs', action.verbId)} ({action.selectedCount}/
          {action.bindingOrder.length})
        </Button>
      ))}
      {semanticTargets.map((target, index) =>
        target.kind === 'subject' ? (
          <div className="flex gap-2" key={`subject:${subjectText(target.subject)}:${index}`}>
            <Button
              size="sm"
              variant="outline"
              className="flex-1 justify-start"
              disabled={!controller}
              onClick={() => {
                if (!controller) return;
                onCommand(
                  () => controller.primaryActivateRuntimeSubject(target.subject),
                  `Primary Activate ${subjectText(target.subject)}`,
                  {
                    recordedAction: createRecordedAction('primary-activate', target.label, {
                      type: 'primary-activate',
                      subject: target.subject,
                    }),
                  },
                );
              }}
            >
              Activate {target.label}
            </Button>
            <Button
              size="sm"
              variant="ghost"
              disabled={!controller}
              onClick={() => {
                if (!controller) return;
                onCommand(
                  () => controller.openRuntimeVerbMenu(target.subject),
                  `Open Verb Menu ${subjectText(target.subject)}`,
                  {
                    recordedAction: createRecordedAction('open-verb-menu', target.label, {
                      type: 'open-verb-menu',
                      subject: target.subject,
                    }),
                  },
                );
              }}
            >
              Menu
            </Button>
          </div>
        ) : (
          <Button
            key={`exit:${target.exitId}:${index}`}
            size="sm"
            variant="outline"
            className="w-full justify-start"
            disabled={!controller}
            onClick={() => {
              if (!controller) return;
              onCommand(
                () => controller.navigateRuntime(target.exitId),
                `Navigate ${target.exitId} sent`,
                {
                  recordedAction: createRecordedAction('navigate', target.label, {
                    type: 'navigate',
                    exitId: target.exitId,
                  }),
                },
              );
            }}
          >
            Navigate {target.label}
          </Button>
        ),
      )}
    </Panel>
  );
}

function parseDebugVariableDraft(
  type: string | undefined,
  text: string,
  enumValues?: readonly string[],
) {
  if (
    type === 'boolean' ||
    type === 'integer' ||
    type === 'number' ||
    type === 'string' ||
    type === 'enum'
  ) {
    return parseVariableValueText(type, text, enumValues);
  }
  try {
    return { ok: true as const, value: JSON.parse(text) };
  } catch {
    return { ok: true as const, value: text };
  }
}

function variableTypeIcon(type: string | undefined) {
  switch (type) {
    case 'boolean':
      return ToggleLeft;
    case 'integer':
    case 'number':
      return Hash;
    case 'string':
      return Text;
    case 'enum':
      return List;
    case 'binary':
      return Binary;
    default:
      return Braces;
  }
}

function VariableDebugRow({
  variable,
  project,
  controlsContext,
  mutationDisabled,
  onCommand,
}: {
  variable: RuntimeDebugSnapshot['variables'][number];
  project: AuthoringProject | null;
  controlsContext: EnginePreviewControlsContext | null;
  mutationDisabled: boolean;
  onCommand: (
    command: RuntimeCommandFactory,
    label: string,
    options?: RuntimeCommandOptions,
  ) => void;
}) {
  const record = recordFor(project, 'variables', variable.id);
  const data = record ? parseVariableData(record.data) : null;
  const [draft, setDraft] = useState(variableValueToText(variable.value));
  const [editing, setEditing] = useState(false);
  useEffect(() => {
    if (!editing) setDraft(variableValueToText(variable.value));
  }, [editing, variable.value]);
  const parsed = parseDebugVariableDraft(data?.type ?? variable.type, draft, data?.enumValues);
  const controller = controlsContext?.controller ?? null;
  const disabled = mutationDisabled || !controller;
  const type = data?.type ?? variable.type;
  const TypeIcon = variableTypeIcon(type);
  const label = fallbackLabel(variable.id, record?.label ?? variable.label);
  const defaultValue = data?.value ?? variable.defaultValue;
  const commit = () => {
    if (!controller || !parsed.ok || disabled) return;
    onCommand(
      () => controller.setRuntimeVariable(variable.id, parsed.value),
      `Debug set ${variable.id}`,
    );
    setEditing(false);
  };
  const cancel = () => {
    setDraft(variableValueToText(variable.value));
    setEditing(false);
  };
  const setValue = (value: unknown) => {
    if (!controller || disabled) return;
    onCommand(() => controller.setRuntimeVariable(variable.id, value), `Debug set ${variable.id}`);
    setEditing(false);
  };
  const editor = (() => {
    if (!editing) return null;
    if (type === 'enum') {
      return (
        <div className="flex min-w-0 flex-[1.25] items-center gap-1">
          <select
            autoFocus
            className="h-7 min-w-0 flex-1 rounded border bg-background px-2 text-xs outline-none focus:border-ring focus:ring-2 focus:ring-ring/30"
            value={draft}
            onBlur={cancel}
            onChange={(event) => {
              const value = event.currentTarget.value;
              setDraft(value);
              setValue(value);
            }}
            onKeyDown={(event) => {
              if (event.key === 'Escape') cancel();
            }}
            aria-label={`Debug variable ${variable.id} value`}
          >
            {(data?.enumValues ?? []).map((value) => (
              <option key={value} value={value}>
                {value}
              </option>
            ))}
          </select>
          <Button
            type="button"
            size="icon-sm"
            variant="ghost"
            className="shrink-0"
            onClick={cancel}
            aria-label={`Cancel editing ${label}`}
          >
            <X className="size-4" />
          </Button>
        </div>
      );
    }
    return (
      <div className="flex min-w-0 flex-[1.25] items-center gap-1">
        <input
          autoFocus
          type={type === 'integer' || type === 'number' ? 'number' : 'text'}
          step={type === 'integer' ? '1' : type === 'number' ? 'any' : undefined}
          className={`h-7 min-w-0 flex-1 rounded border bg-background px-2 font-mono text-xs outline-none focus:border-ring focus:ring-2 focus:ring-ring/30 ${!parsed.ok ? 'border-destructive' : ''}`}
          value={draft}
          onChange={(event) => setDraft(event.currentTarget.value)}
          onBlur={cancel}
          onKeyDown={(event) => {
            if (event.key === 'Enter') commit();
            if (event.key === 'Escape') cancel();
          }}
          aria-label={`Debug variable ${variable.id} value`}
          aria-invalid={!parsed.ok}
          title={!parsed.ok ? parsed.message : undefined}
        />
        <Button
          type="button"
          size="icon-sm"
          variant="ghost"
          className="shrink-0"
          onClick={cancel}
          aria-label={`Cancel editing ${label}`}
        >
          <X className="size-4" />
        </Button>
      </div>
    );
  })();
  return (
    <div
      className={`group flex h-8 items-center gap-2 border-b px-1 text-xs last:border-b-0 ${!editing && type !== 'boolean' && !disabled ? 'cursor-pointer hover:bg-muted/30' : ''}`}
      onClick={() => {
        if (!editing && type !== 'boolean' && !disabled) setEditing(true);
      }}
    >
      <TooltipProvider>
        <Tooltip>
          <TooltipTrigger
            render={
              <span className="flex h-6 w-6 shrink-0 items-center justify-center rounded text-muted-foreground" />
            }
          >
            <TypeIcon className="h-3.5 w-3.5" />
          </TooltipTrigger>
          <TooltipContent
            side="left"
            align="center"
            sideOffset={8}
            className="block max-w-72 space-y-1"
          >
            <div>
              <span className="font-medium">Type:</span> {type ?? 'unknown'}
            </div>
            <div>
              <span className="font-medium">Default:</span>{' '}
              <span className="font-mono">{stringifyValue(defaultValue)}</span>
            </div>
            <div>
              <span className="font-medium">ID:</span>{' '}
              <span className="font-mono">{variable.id}</span>
            </div>
          </TooltipContent>
        </Tooltip>
      </TooltipProvider>
      <span className="min-w-0 flex-1 truncate font-medium" title={`${label} (${variable.id})`}>
        {label}
      </span>
      {variable.dirty || variable.overridden ? (
        <span
          className="h-1.5 w-1.5 shrink-0 rounded-full bg-primary"
          title="Changed from default"
        />
      ) : null}
      {editing ? (
        editor
      ) : (
        <>
          {type === 'boolean' ? (
            <Switch
              checked={Boolean(variable.value)}
              disabled={disabled}
              onCheckedChange={(checked) => setValue(Boolean(checked))}
              aria-label={`Set ${label}`}
            />
          ) : (
            <span
              className="min-w-0 max-w-[45%] truncate font-mono text-muted-foreground"
              title={variableValueToText(variable.value)}
            >
              {variableValueToText(variable.value)}
            </span>
          )}
          <div className="flex shrink-0 opacity-0 transition-opacity group-hover:opacity-100 group-focus-within:opacity-100">
            <Button
              size="icon"
              variant="ghost"
              className="h-6 w-6"
              disabled={disabled}
              onClick={(event) => {
                event.stopPropagation();
                if (controller)
                  onCommand(
                    () => controller.resetRuntimeVariable(variable.id),
                    `Debug reset ${variable.id}`,
                  );
              }}
              aria-label={`Reset ${label}`}
            >
              <RotateCcw className="h-3.5 w-3.5" />
            </Button>
          </div>
        </>
      )}
    </div>
  );
}

function VariablesPanel({
  snapshot,
  project,
  controlsContext,
  mutationDisabled,
  onCommand,
}: {
  snapshot: RuntimeDebugSnapshot | null;
  project: AuthoringProject | null;
  controlsContext: EnginePreviewControlsContext | null;
  mutationDisabled: boolean;
  onCommand: (
    command: RuntimeCommandFactory,
    label: string,
    options?: RuntimeCommandOptions,
  ) => void;
}) {
  const variables = useMemo(() => snapshot?.variables ?? [], [snapshot?.variables]);
  const [query, setQuery] = useState('');
  const normalizedQuery = query.trim().toLowerCase();
  const filteredVariables = useMemo(() => {
    if (!normalizedQuery) return variables;
    return variables.filter((variable) => {
      const record = recordFor(project, 'variables', variable.id);
      const label = fallbackLabel(variable.id, record?.label ?? variable.label);
      return [variable.id, label, variable.type, variableValueToText(variable.value)].some(
        (value) => String(value).toLowerCase().includes(normalizedQuery),
      );
    });
  }, [normalizedQuery, project, variables]);
  return (
    <Panel
      title="Variables"
      icon={<Database className="h-3.5 w-3.5" />}
      summary={`${variables.length}`}
    >
      {variables.length === 0 ? (
        <div className="text-xs text-muted-foreground">
          No runtime variables in the latest snapshot.
        </div>
      ) : null}
      {variables.length > 0 ? (
        <div className="space-y-2">
          {variables.length > 3 ? (
            <SearchInput
              inputClassName="h-7"
              value={query}
              onValueChange={setQuery}
              placeholder="Search variables"
              aria-label="Search variables"
              clearAriaLabel="Clear variable search"
            />
          ) : null}
          <div className="max-h-[350px] overflow-y-auto">
            {filteredVariables.map((variable) => (
              <VariableDebugRow
                key={variable.id}
                variable={variable}
                project={project}
                controlsContext={controlsContext}
                mutationDisabled={mutationDisabled}
                onCommand={onCommand}
              />
            ))}
            {filteredVariables.length === 0 ? (
              <div className="px-2 py-3 text-center text-xs text-muted-foreground">
                No matching variables.
              </div>
            ) : null}
          </div>
        </div>
      ) : null}
    </Panel>
  );
}

function InventoryPanel({
  snapshot,
  project,
  controlsContext,
  mutationDisabled,
  onCommand,
}: {
  snapshot: RuntimeDebugSnapshot | null;
  project: AuthoringProject | null;
  controlsContext: EnginePreviewControlsContext | null;
  mutationDisabled: boolean;
  onCommand: (
    command: RuntimeCommandFactory,
    label: string,
    options?: RuntimeCommandOptions,
  ) => void;
}) {
  const inventory = snapshot?.inventory ?? [];
  const objectIds = useMemo(() => (project ? Object.keys(project.interactables) : []), [project]);
  const [selectedObjectId, setSelectedObjectId] = useState('');
  useEffect(() => {
    if (!selectedObjectId && objectIds[0]) setSelectedObjectId(objectIds[0]);
    else if (selectedObjectId && !objectIds.includes(selectedObjectId))
      setSelectedObjectId(objectIds[0] ?? '');
  }, [objectIds, selectedObjectId]);
  const controller = controlsContext?.controller ?? null;
  const disabled = mutationDisabled || !controller;
  return (
    <Panel
      title="Inventory"
      icon={<PackagePlus className="h-3.5 w-3.5" />}
      summary={`${inventory.length}`}
    >
      <div className="flex gap-2">
        <select
          className="h-7 min-w-0 flex-1 rounded-md border bg-background px-2 text-xs"
          value={selectedObjectId}
          onChange={(event) => setSelectedObjectId(event.target.value)}
          aria-label="Debug object to give"
        >
          {objectIds.map((id) => (
            <option key={id} value={id}>
              {labelById(project, 'interactables', id)} ({id})
            </option>
          ))}
        </select>
        <Button
          className="!h-7 shrink-0"
          size="sm"
          variant="secondary"
          disabled={disabled || !selectedObjectId}
          onClick={() =>
            controller &&
            onCommand(
              () => controller.giveRuntimeObject(selectedObjectId),
              `Debug give ${selectedObjectId}`,
            )
          }
        >
          Debug give
        </Button>
      </div>
      {inventory.length === 0 ? (
        <div className="text-xs text-muted-foreground">
          Inventory is empty in the latest snapshot.
        </div>
      ) : null}
      {inventory.map((item) => (
        <div key={item.id} className="rounded-md border p-2 text-xs">
          <div className="flex items-center justify-between gap-2">
            <span className="font-medium">{labelById(project, 'interactables', item.id)}</span>
            {item.selected ? <Badge>selected</Badge> : null}
          </div>
          <div className="mt-1 font-mono text-[11px] text-muted-foreground">{item.id}</div>
          <InfoRow label="Location" value={labelEntity(project, item.location)} />
          <div className="mt-2 flex gap-2">
            <Button
              size="sm"
              variant="outline"
              disabled={disabled}
              onClick={() =>
                controller &&
                onCommand(
                  () => controller.removeRuntimeInventoryObject(item.id),
                  `Debug remove ${item.id}`,
                )
              }
            >
              Debug remove
            </Button>
            <Button
              size="sm"
              variant="ghost"
              disabled={!controller}
              onClick={() =>
                controller &&
                onCommand(
                  () => controller.selectRuntimeSubjects([{ kind: 'interactable', id: item.id }]),
                  `Selected ${item.id}`,
                  {
                    recordedAction: createRecordedAction('select-subjects', `Select ${item.id}`, {
                      type: 'select-subjects',
                      subjects: [{ kind: 'interactable', id: item.id }],
                    }),
                  },
                )
              }
            >
              Select
            </Button>
          </div>
        </div>
      ))}
    </Panel>
  );
}

function RoomObjectToolsPanel({
  snapshot,
  project,
  controlsContext,
  mutationDisabled,
  onCommand,
}: {
  snapshot: RuntimeDebugSnapshot | null;
  project: AuthoringProject | null;
  controlsContext: EnginePreviewControlsContext | null;
  mutationDisabled: boolean;
  onCommand: (
    command: RuntimeCommandFactory,
    label: string,
    options?: RuntimeCommandOptions,
  ) => void;
}) {
  const objects = project ? Object.entries(project.interactables).slice(0, 6) : [];
  const roomItems = useMemo(
    () =>
      filterSelectorItems(buildCommandPaletteItems(project), {
        collections: ['rooms'],
        includeActions: false,
      }),
    [project],
  );
  const [roomSelectorOpen, setRoomSelectorOpen] = useState(false);
  const controller = controlsContext?.controller ?? null;
  const debugDisabled = mutationDisabled || !controller;
  return (
    <>
      <Panel
        title="World tools"
        icon={<MousePointer2 className="h-3.5 w-3.5" />}
        summary={
          snapshot?.currentRoomId ? labelById(project, 'rooms', snapshot.currentRoomId) : 'No room'
        }
      >
        <Button
          size="sm"
          variant="secondary"
          disabled={debugDisabled || roomItems.length === 0}
          onClick={() => setRoomSelectorOpen(true)}
        >
          Teleport to Room
        </Button>
        <div className="text-xs font-medium">Object helpers</div>
        <div className="grid grid-cols-2 gap-1">
          {objects.map(([id, object]) => (
            <Button
              key={id}
              size="sm"
              variant="outline"
              disabled={debugDisabled}
              onClick={() =>
                controller && onCommand(() => controller.giveRuntimeObject(id), `Debug give ${id}`)
              }
            >
              {object.label || id}
            </Button>
          ))}
        </div>
        <Button
          size="sm"
          variant="ghost"
          disabled={!controller}
          onClick={() =>
            controller &&
            onCommand(
              () => controller.clearRuntimeSubjectSelection(),
              'Subject selection cleared',
              {
                recordedAction: createRecordedAction(
                  'clear-subject-selection',
                  'Clear subject selection',
                  { type: 'clear-subject-selection' },
                ),
              },
            )
          }
        >
          Clear subject selection
        </Button>
      </Panel>
      <SearchSelectorDialog
        open={roomSelectorOpen}
        title="Teleport to Room"
        placeholder="Search rooms..."
        emptyMessage="No rooms found."
        items={roomItems}
        selectedId={snapshot?.currentRoomId ? `record:rooms:${snapshot.currentRoomId}` : null}
        onSelect={(item) => {
          if (!controller || !item.entityId) return;
          onCommand(
            () => controller.teleportRuntimeRoom(item.entityId!),
            `Debug teleport ${item.entityId}`,
          );
        }}
        onOpenChange={setRoomSelectorOpen}
      />
    </>
  );
}

function SaveSnapshotPanel({ snapshot }: { snapshot: RuntimeDebugSnapshot | null }) {
  const json = snapshot ? stringifyValue(snapshot.saveSnapshot) : '{}';
  return (
    <Panel
      title="Save data"
      icon={<Save className="h-3.5 w-3.5" />}
      summary={snapshot ? 'Available' : 'Unavailable'}
    >
      <Button
        size="sm"
        variant="outline"
        disabled={!snapshot}
        onClick={() => void navigator.clipboard?.writeText(json)}
      >
        <Clipboard className="h-3.5 w-3.5" />
        Copy JSON
      </Button>
      <pre className="max-h-56 overflow-auto rounded-md bg-muted p-2 text-[11px] leading-relaxed">
        {json}
      </pre>
    </Panel>
  );
}

function RecorderPanel({
  draft,
  targetTestId,
  compiledProjectFreshness,
  onTargetTestIdChange,
  onStart,
  onStop,
  onClear,
  onUndoLast,
  onReplay,
  onSaveNew,
  onApplyExisting,
  onOpenSavedTest,
}: {
  draft: RecordedTestDraft;
  targetTestId: string;
  compiledProjectFreshness: CompiledProjectFreshness;
  onTargetTestIdChange: (value: string) => void;
  onStart: () => void;
  onStop: () => void;
  onClear: () => void;
  onUndoLast: () => void;
  onReplay: () => void;
  onSaveNew: () => void;
  onApplyExisting: () => void;
  onOpenSavedTest: () => void;
}) {
  const isRecording = draft.mode === 'recording';
  const isReplaying = draft.mode === 'replaying';
  const canSave = !isRecording && !isReplaying && draft.actions.length > 0;
  const recordingStale = isRecording && compiledProjectFreshness === 'stale';
  return (
    <Panel
      title="Recorder"
      icon={<FilePlus2 className="h-3.5 w-3.5" />}
      summary={`${draft.actions.length} actions · ${draft.mode}`}
      defaultOpen
    >
      <div className="flex flex-wrap gap-1">
        <Badge
          variant={isRecording ? 'default' : draft.mode === 'failed' ? 'destructive' : 'secondary'}
        >
          {draft.mode}
        </Badge>
        <Badge variant="outline">
          {draft.actions.length} action{draft.actions.length === 1 ? '' : 's'}
        </Badge>
        <Badge variant="outline">{draft.traceEvents.length} trace</Badge>
      </div>
      <div className="grid grid-cols-2 gap-1">
        <Button
          size="sm"
          variant="secondary"
          disabled={isRecording || isReplaying}
          onClick={onStart}
        >
          Start Recording
        </Button>
        <Button size="sm" variant="outline" disabled={!isRecording} onClick={onStop}>
          Stop
        </Button>
        <Button
          size="sm"
          variant="ghost"
          disabled={isReplaying || (draft.actions.length === 0 && draft.traceEvents.length === 0)}
          onClick={onClear}
        >
          Clear
        </Button>
        <Button
          size="sm"
          variant="ghost"
          disabled={isReplaying || draft.actions.length === 0}
          onClick={onUndoLast}
        >
          Undo Last
        </Button>
        <Button
          size="sm"
          variant="outline"
          disabled={isRecording || isReplaying || draft.actions.length === 0}
          onClick={onReplay}
        >
          Replay
        </Button>
        <Button size="sm" variant="outline" disabled={!canSave} onClick={onSaveNew}>
          Save as New Test
        </Button>
        <Button
          size="sm"
          variant="outline"
          disabled={!canSave || !targetTestId.trim()}
          onClick={onApplyExisting}
        >
          Apply to Existing Test
        </Button>
      </div>
      <div className="flex gap-1">
        <Input
          className="h-8 text-xs"
          value={targetTestId}
          onChange={(event) => onTargetTestIdChange(event.target.value)}
          placeholder="Existing test id"
        />
        <Button
          size="sm"
          variant="ghost"
          disabled={!draft.savedTestId}
          onClick={onOpenSavedTest}
          title="Open saved test"
        >
          <FolderOpen className="h-4 w-4" />
        </Button>
      </div>
      <div className="rounded-md border bg-muted/40 p-2 text-[11px] text-muted-foreground">
        Recording captures accepted runtime semantic inputs from this preview tab. Debug-only
        mutation controls and UI gestures are not recorded.
      </div>
      {recordingStale ? (
        <div className="rounded-md border border-destructive/40 bg-destructive/10 p-2 text-xs text-destructive">
          Recording is using an older runtime snapshot. Restart with the latest project before
          recording if the new project edits should be included.
        </div>
      ) : null}
      {draft.replayError ? (
        <div className="rounded-md border border-destructive/40 p-2 text-xs text-destructive">
          {draft.replayError}
        </div>
      ) : null}
      {draft.saveError ? (
        <div className="rounded-md border border-destructive/40 p-2 text-xs text-destructive">
          {draft.saveError}
        </div>
      ) : null}
      {draft.savedTestId ? (
        <div className="rounded-md border p-2 text-xs text-muted-foreground">
          Saved test: <span className="font-mono">{draft.savedTestId}</span>
        </div>
      ) : null}
      <div className="space-y-1">
        <div className="text-xs font-medium">Actions</div>
        {draft.actions.length === 0 ? (
          <div className="text-xs text-muted-foreground">No recorded player actions yet.</div>
        ) : null}
        {draft.actions.map((action, index) => (
          <div key={action.id} className="rounded-md border p-2 text-xs">
            <div className="flex items-center justify-between gap-2">
              <span>
                {index + 1}. {recordedActionLabel(action)}
              </span>
              <Badge variant="outline">runtime-input</Badge>
            </div>
            <div className="mt-1 font-mono text-[11px] text-muted-foreground">
              {stringifyValue(action.input)}
            </div>
          </div>
        ))}
      </div>
      <div className="space-y-1">
        <div className="text-xs font-medium">Trace events</div>
        {draft.traceEvents.slice(0, 6).map((event) => (
          <div key={event.id} className="rounded-md border p-2 text-xs">
            <div className="flex items-center gap-2">
              <Badge
                variant={
                  event.severity === 'error'
                    ? 'destructive'
                    : event.severity === 'warning'
                      ? 'secondary'
                      : 'outline'
                }
              >
                {event.severity}
              </Badge>
              <span>{event.label}</span>
            </div>
            {event.detail ? (
              <div className="mt-1 font-mono text-[11px] text-muted-foreground">{event.detail}</div>
            ) : null}
          </div>
        ))}
      </div>
    </Panel>
  );
}

function CompiledProjectStaleWarning({
  project,
  blockers,
  freshness,
  actionAvailable,
  onReloadLatest,
}: {
  project: AuthoringProject | null;
  blockers: ProjectValidationDiagnostic[];
  freshness: CompiledProjectFreshness;
  actionAvailable: boolean;
  onReloadLatest: () => void;
}) {
  const { t } = useTranslation('workspace');
  const hasLoadedRuntime = freshness === 'stale';
  const distinctBlockers = [
    ...new Map(
      blockers.map((diagnostic) => [`${diagnostic.path}\u0000${diagnostic.message}`, diagnostic]),
    ).values(),
  ];
  const blockerCount = distinctBlockers.length;
  const reloadLabel = hasLoadedRuntime ? 'Restart with latest project' : 'Load latest project';
  return (
    <div className="border-b border-amber-500/40 bg-amber-500/10 px-3 py-1.5 text-xs text-amber-900 dark:text-amber-200">
      <div className="flex min-w-0 items-center gap-2">
        <AlertTriangle className="h-4 w-4 shrink-0" />
        <div className="flex min-w-0 flex-1 items-center gap-2">
          <span className="min-w-0 truncate font-medium">
            {blockerCount > 0
              ? hasLoadedRuntime
                ? `Project changed; ${blockerCount} Play blocker${blockerCount === 1 ? '' : 's'} prevent restart.`
                : `${blockerCount} Play blocker${blockerCount === 1 ? '' : 's'}.`
              : hasLoadedRuntime
                ? 'Project changed since this Play session was loaded.'
                : 'Project is ready to load for Play.'}
          </span>
          {blockerCount > 0 ? (
            <TooltipProvider delay={150}>
              <div className="flex shrink-0 items-center gap-0.5" aria-label="Play blockers">
                {distinctBlockers.slice(0, 6).map((diagnostic, index) => {
                  const message = localizedDiagnosticMessage(diagnostic, t);
                  const target = project
                    ? resolveProjectDiagnosticTarget(project, diagnostic.path)
                    : null;
                  const icon = (
                    <button
                      type="button"
                      aria-label={`Play blocker ${index + 1}: ${message}`}
                      className={`flex h-5 w-5 items-center justify-center rounded-sm ${target ? 'hover:bg-amber-500/20 focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-amber-500' : 'cursor-default'}`}
                      onClick={target ? () => navigateToWorkbenchTarget(target) : undefined}
                    >
                      <AlertCircle className="h-3.5 w-3.5" />
                    </button>
                  );
                  return (
                    <Tooltip key={`${diagnostic.code}:${diagnostic.path}:${index}`}>
                      <TooltipTrigger render={icon} />
                      <TooltipContent side="bottom" align="center" className="max-w-80 space-y-1">
                        <div>{message}</div>
                        {diagnostic.path ? (
                          <div className="break-all font-mono text-[10px] opacity-75">
                            {diagnostic.path}
                          </div>
                        ) : null}
                        {target ? (
                          <div className="text-[10px] opacity-75">Click to open.</div>
                        ) : null}
                      </TooltipContent>
                    </Tooltip>
                  );
                })}
                {blockerCount > 6 ? (
                  <Tooltip>
                    <TooltipTrigger
                      render={
                        <button
                          type="button"
                          className="rounded px-1 text-[10px] font-medium hover:bg-amber-500/20 focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-amber-500"
                          aria-label={`Show ${blockerCount - 6} more Play blockers`}
                        >
                          +{blockerCount - 6}
                        </button>
                      }
                    />
                    <TooltipContent
                      side="bottom"
                      align="end"
                      className="max-h-64 max-w-96 space-y-2 overflow-auto"
                    >
                      {distinctBlockers.slice(6).map((diagnostic) => {
                        const message = localizedDiagnosticMessage(diagnostic, t);
                        return (
                          <div key={`${diagnostic.code}:${diagnostic.path}:${diagnostic.message}`}>
                            <div>{message}</div>
                            {diagnostic.path ? (
                              <div className="break-all font-mono text-[10px] opacity-75">
                                {diagnostic.path}
                              </div>
                            ) : null}
                          </div>
                        );
                      })}
                    </TooltipContent>
                  </Tooltip>
                ) : null}
              </div>
            </TooltipProvider>
          ) : null}
        </div>
        {blockerCount === 0 && actionAvailable ? (
          <Button
            size="icon-sm"
            variant="ghost"
            className="shrink-0 text-current hover:bg-amber-500/20"
            onClick={onReloadLatest}
            aria-label={reloadLabel}
            title={reloadLabel}
          >
            <RefreshCw className="h-3.5 w-3.5" />
          </Button>
        ) : null}
      </div>
    </div>
  );
}

function RuntimeInspector({
  devtoolsSnapshot,
  debuggerSupported,
  debugReportSupported,
  snapshotStore,
  project,
  controlsContext,
  compiledProjectState,
  canReloadLatestProject,
  runtimeBlockers,
  mode,
  recorderDraft,
  targetTestId,
  onTargetTestIdChange,
  onModeChange,
  onCommand,
  onReloadLatestProject,
  onRecorderStart,
  onRecorderStop,
  onRecorderClear,
  onRecorderUndoLast,
  onRecorderReplay,
  onRecorderSaveNew,
  onRecorderApplyExisting,
  onOpenSavedTest,
}: {
  devtoolsSnapshot: DevtoolsSnapshot | null;
  debuggerSupported: boolean;
  debugReportSupported: boolean;
  snapshotStore: RuntimeSnapshotStore;
  project: AuthoringProject | null;
  controlsContext: EnginePreviewControlsContext | null;
  compiledProjectState: FullGamePreviewCompiledProjectState;
  canReloadLatestProject: boolean;
  runtimeBlockers: ProjectValidationDiagnostic[];
  mode: FullGamePreviewMode;
  recorderDraft: RecordedTestDraft;
  targetTestId: string;
  onTargetTestIdChange: (value: string) => void;
  onModeChange: (mode: FullGamePreviewMode) => void;
  onCommand: (
    command: RuntimeCommandFactory,
    label: string,
    options?: RuntimeCommandOptions,
  ) => void;
  onReloadLatestProject: () => void;
  onRecorderStart: () => void;
  onRecorderStop: () => void;
  onRecorderClear: () => void;
  onRecorderUndoLast: () => void;
  onRecorderReplay: () => void;
  onRecorderSaveNew: () => void;
  onRecorderApplyExisting: () => void;
  onOpenSavedTest: () => void;
}) {
  const snapshot = useStore(snapshotStore, (state) => state.snapshot);
  const mutationDisabled = mode === 'recording';
  const projectReloadAvailable = canReloadLatestProject;
  return (
    <aside className="flex h-full min-h-0 w-full flex-col bg-background">
      <div className="shrink-0 border-b bg-background px-3 py-2">
        <div className="flex items-center justify-between gap-2">
          <div className="min-w-0">
            <div className="text-sm font-semibold">Play Inspector</div>
            <div className="truncate text-[11px] text-muted-foreground">
              {snapshot?.currentRoomId
                ? `In ${labelById(project, 'rooms', snapshot.currentRoomId)}`
                : 'Runtime tools and live state'}
            </div>
          </div>
          <div
            className="flex rounded-md border bg-muted/60 p-0.5"
            role="group"
            aria-label="Play inspector mode"
          >
            <Button
              className={`h-7 px-2.5 ${mode === 'debug' ? 'bg-background text-foreground shadow-sm hover:bg-background' : 'text-muted-foreground'}`}
              size="sm"
              variant="ghost"
              aria-pressed={mode === 'debug'}
              onClick={() => onModeChange('debug')}
            >
              Debug
            </Button>
            <Button
              className={`h-7 px-2.5 ${mode === 'recording' ? 'bg-background text-foreground shadow-sm hover:bg-background' : 'text-muted-foreground'}`}
              size="sm"
              variant="ghost"
              aria-pressed={mode === 'recording'}
              onClick={() => onModeChange('recording')}
            >
              Recording
            </Button>
          </div>
        </div>
      </div>
      {compiledProjectState.freshness === 'stale' || runtimeBlockers.length > 0 ? (
        <CompiledProjectStaleWarning
          project={project}
          blockers={runtimeBlockers}
          freshness={compiledProjectState.freshness}
          actionAvailable={projectReloadAvailable}
          onReloadLatest={onReloadLatestProject}
        />
      ) : null}
      <div className="min-h-0 flex-1 overflow-y-auto overscroll-contain">
        {mode === 'recording' ? (
          <RecorderPanel
            draft={recorderDraft}
            targetTestId={targetTestId}
            compiledProjectFreshness={compiledProjectState.freshness}
            onTargetTestIdChange={onTargetTestIdChange}
            onStart={onRecorderStart}
            onStop={onRecorderStop}
            onClear={onRecorderClear}
            onUndoLast={onRecorderUndoLast}
            onReplay={onRecorderReplay}
            onSaveNew={onRecorderSaveNew}
            onApplyExisting={onRecorderApplyExisting}
            onOpenSavedTest={onOpenSavedTest}
          />
        ) : null}
        {mode === 'debug' ? (
          <div className="border-b px-3 py-2">
            <DebugReportExportButton
              supported={debugReportSupported}
              requestReport={
                controlsContext
                  ? () => controlsContext.controller.requestDevtoolsDebugReport()
                  : null
              }
            />
          </div>
        ) : null}
        <RmlUiDebuggerControls
          snapshot={devtoolsSnapshot}
          controls={controlsContext}
          supported={debuggerSupported}
        />
        {mode === 'debug' ? <DevtoolsInputPanel snapshot={devtoolsSnapshot} /> : null}
        {mode === 'debug' ? <DevtoolsRmlUiPanel snapshot={devtoolsSnapshot} /> : null}
        {mode === 'debug' ? <DevtoolsStagePanel snapshot={devtoolsSnapshot} /> : null}
        <RuntimeSummaryPanel snapshot={snapshot} />
        <InputAvailabilityPanel
          snapshot={snapshot}
          project={project}
          controlsContext={controlsContext}
          onCommand={onCommand}
        />
        <ResolverAnalysisPanel snapshot={snapshot} project={project} />
        {mode === 'debug' ? (
          <>
            <VariablesPanel
              snapshot={snapshot}
              project={project}
              controlsContext={controlsContext}
              mutationDisabled={mutationDisabled}
              onCommand={onCommand}
            />
            <InventoryPanel
              snapshot={snapshot}
              project={project}
              controlsContext={controlsContext}
              mutationDisabled={mutationDisabled}
              onCommand={onCommand}
            />
            <RoomObjectToolsPanel
              snapshot={snapshot}
              project={project}
              controlsContext={controlsContext}
              mutationDisabled={mutationDisabled}
              onCommand={onCommand}
            />
            <SaveSnapshotPanel snapshot={snapshot} />
          </>
        ) : null}
      </div>
    </aside>
  );
}

type CheckpointIndicatorState = 'failure' | 'empty' | 'ready' | 'blocked';

function checkpointIndicatorState(
  snapshot: RuntimeDebugCheckpointSnapshot,
): CheckpointIndicatorState {
  if (snapshot.issues.some((issue) => CHECKPOINT_FAILURE_REASONS.has(issue.reason)))
    return 'failure';
  if (!snapshot.retained) return 'empty';
  if (snapshot.canCapture) return 'ready';
  return 'blocked';
}

function CheckpointStatusIndicator({ snapshot }: { snapshot: RuntimeDebugSnapshot | null }) {
  const { t } = useTranslation('workspace');
  if (!snapshot?.running || !isRuntimeDebugCheckpointSnapshot(snapshot.saveSnapshot)) return null;

  const checkpoint = snapshot.saveSnapshot;
  const state = checkpointIndicatorState(checkpoint);
  const stateLabel = t(`preview.checkpointStatus.state.${state}`);
  const barrierIssues = checkpoint.issues.filter((issue) => issue.hasBarrier);
  const checkpointIssues = checkpoint.issues.filter((issue) => !issue.hasBarrier);
  let elapsed: string | null = null;
  if (checkpoint.retained && checkpoint.replayDistance.playTimeMs > 0) {
    const playTimeMs = checkpoint.replayDistance.playTimeMs;
    if (playTimeMs < 1000) {
      elapsed = t('preview.checkpointStatus.duration.lessThanSecond');
    } else {
      const totalSeconds = Math.floor(playTimeMs / 1000);
      elapsed =
        totalSeconds < 60
          ? t('preview.checkpointStatus.duration.seconds', { seconds: totalSeconds })
          : t('preview.checkpointStatus.duration.minutesSeconds', {
              minutes: Math.floor(totalSeconds / 60),
              seconds: totalSeconds % 60,
            });
    }
  }
  const dotClass = {
    failure: 'bg-destructive',
    empty: 'bg-muted-foreground',
    ready: 'bg-emerald-500',
    blocked: 'bg-amber-400',
  }[state];

  return (
    <TooltipProvider delay={150}>
      <Tooltip>
        <TooltipTrigger
          render={
            <span
              role="status"
              tabIndex={0}
              aria-label={stateLabel}
              data-testid="checkpoint-status-indicator"
              data-state={state}
              className="inline-flex size-5 shrink-0 items-center justify-center rounded-sm focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-ring/40"
            >
              <span className={`size-2.5 rounded-full ${dotClass}`} />
            </span>
          }
        />
        <TooltipContent side="bottom" align="end" className="max-w-80 space-y-2">
          <div className="font-medium">{stateLabel}</div>
          {elapsed ? <div>{t('preview.checkpointStatus.lastSafe', { elapsed })}</div> : null}
          {barrierIssues.length > 0 ? (
            <div className="space-y-1">
              <div className="font-medium">{t('preview.checkpointStatus.barriers')}</div>
              <ul className="list-disc space-y-0.5 pl-4">
                {barrierIssues.map((issue, index) => (
                  <li key={`${issue.reason}:${issue.code}:${index}`}>{issue.message}</li>
                ))}
              </ul>
            </div>
          ) : null}
          {checkpointIssues.length > 0 ? (
            <div className="space-y-1">
              <div className="font-medium">{t('preview.checkpointStatus.issues')}</div>
              <ul className="list-disc space-y-0.5 pl-4">
                {checkpointIssues.map((issue, index) => (
                  <li key={`${issue.reason}:${issue.code}:${index}`}>{issue.message}</li>
                ))}
              </ul>
            </div>
          ) : null}
        </TooltipContent>
      </Tooltip>
    </TooltipProvider>
  );
}

function FullGamePreviewTransportBar({
  context,
  playerSupported,
  playerGeneration,
  compiledProjectState,
  project,
  snapshotStore,
  onRuntimeCommand,
  runtimeBlockers,
  assetMemoryTarget,
  assetMemory,
  onAssetMemoryTargetChange,
  onAssetMemoryChange,
  videoQuality,
  onVideoQualityChange,
  videoReadiness,
  onVideoReadinessChange,
}: {
  context: EnginePreviewControlsContext;
  playerSupported: boolean;
  playerGeneration: string;
  compiledProjectState: FullGamePreviewCompiledProjectState;
  project: AuthoringProject | null;
  snapshotStore: RuntimeSnapshotStore;
  onRuntimeCommand: (
    command: RuntimeCommandFactory,
    label: string,
    options?: RuntimeCommandOptions,
  ) => void;
  runtimeBlockers: ProjectValidationDiagnostic[];
  assetMemoryTarget: EnginePreviewAssetMemoryTarget;
  assetMemory: AssetMemoryProfile;
  onAssetMemoryTargetChange: (target: EnginePreviewAssetMemoryTarget) => void;
  onAssetMemoryChange: (selection: AssetMemoryProfile) => void;
  videoQuality: 'editor' | 'export';
  onVideoQualityChange: (quality: 'editor' | 'export') => void;
  videoReadiness: PlayVideoReadinessMode;
  onVideoReadinessChange: (mode: PlayVideoReadinessMode) => void;
}) {
  const { t } = useTranslation('workspace');
  const snapshot = useStore(snapshotStore, (state) => state.snapshot);
  const runtimeDisabled = context.connectionState !== 'ready';
  const currentRuntimeBlocked = runtimeBlockers.length > 0;
  const currentRoom = snapshot?.currentRoomId
    ? ({
        type: 'room',
        id: snapshot.currentRoomId,
        collection: 'rooms',
        label: project?.rooms[snapshot.currentRoomId]?.label,
      } as RuntimeDebugEntityRef)
    : null;
  const currentEntityIsCurrentRoom =
    snapshot?.currentEntity?.collection === 'rooms' &&
    snapshot.currentEntity.id === snapshot.currentRoomId;

  return (
    <div className="flex h-10 shrink-0 items-center gap-2 border-b px-3">
      <Button
        size="sm"
        variant="ghost"
        onClick={context.reload}
        disabled={
          runtimeDisabled || currentRuntimeBlocked || compiledProjectState.freshness === 'stale'
        }
        aria-label="Reload engine preview"
        title="Reload engine preview"
      >
        <RefreshCw className="h-4 w-4" />
      </Button>
      <Button
        size="sm"
        variant="ghost"
        onClick={() => onRuntimeCommand(() => context.controller.runtimeReset(), 'Runtime reset')}
        disabled={runtimeDisabled || currentRuntimeBlocked}
        aria-label="Reset game runtime"
        title="Reset game runtime"
      >
        <RotateCcw className="h-4 w-4" />
      </Button>
      <Button
        size="sm"
        variant="outline"
        onClick={() =>
          onRuntimeCommand(
            () => context.controller.fastForwardRuntimeToInput(),
            'Fast-forward requested',
          )
        }
        disabled={runtimeDisabled}
      >
        <FastForward className="h-4 w-4" />
        Fast-forward
      </Button>
      {playerSupported && project && (
        <PreviewPlayerControls
          key={playerGeneration}
          controller={context.controller}
          project={project}
          disabled={
            runtimeDisabled || currentRuntimeBlocked || compiledProjectState.freshness !== 'fresh'
          }
        />
      )}
      <div className="ml-auto flex min-w-0 items-center gap-1">
        <RuntimeEntityButton
          entity={snapshot?.currentEntity}
          project={project}
          label="Current entity"
        />
        {!currentEntityIsCurrentRoom ? (
          <RuntimeEntityButton entity={currentRoom} project={project} label="Current room" />
        ) : null}
      </div>
      <label className="flex items-center gap-1 text-xs text-muted-foreground">
        Video
        <select
          aria-label="Play video quality"
          className="h-7 rounded border bg-background px-1.5 text-xs text-foreground"
          value={videoQuality}
          onChange={(event) =>
            onVideoQualityChange(event.currentTarget.value as 'editor' | 'export')
          }
        >
          <option value="editor">Editor quality</option>
          <option value="export">Export quality</option>
        </select>
      </label>
      <label className="flex items-center gap-1 text-xs text-muted-foreground">
        {t('preview.videoDemandWait.simulatingReadinessModeLabel')}
        <select
          aria-label="Play pending videos"
          className="h-7 rounded border bg-background px-1.5 text-xs text-foreground"
          value={videoReadiness}
          onChange={(event) =>
            onVideoReadinessChange(event.currentTarget.value as PlayVideoReadinessMode)
          }
        >
          <option value="wait">{t('preview.videoDemandWait.readinessWait')}</option>
          <option value="placeholder">{t('preview.videoDemandWait.readinessPlaceholder')}</option>
        </select>
      </label>
      <label className="flex items-center gap-1 text-xs text-muted-foreground">
        Target
        <select
          className="h-7 rounded border bg-background px-1.5 text-xs text-foreground"
          value={assetMemoryTarget}
          onChange={(event) =>
            onAssetMemoryTargetChange(event.currentTarget.value as EnginePreviewAssetMemoryTarget)
          }
        >
          <option value="desktop">Desktop</option>
          <option value="android">Android</option>
          <option value="web">Web</option>
        </select>
      </label>
      <label className="flex items-center gap-1 text-xs text-muted-foreground">
        Memory
        <select
          className="h-7 max-w-36 rounded border bg-background px-1.5 text-xs text-foreground"
          value={previewAssetMemorySelectionValue(assetMemory)}
          onChange={(event) =>
            onAssetMemoryChange(previewAssetMemorySelectionFromValue(event.currentTarget.value))
          }
        >
          <option value="builtin:low">Low</option>
          <option value="builtin:balanced">Balanced</option>
          <option value="builtin:high">High</option>
          {project?.export.assetMemoryPolicies.length ? (
            <optgroup label="Project policies">
              {project.export.assetMemoryPolicies.map((policy) => (
                <option key={policy.id} value={`policy:${policy.id}`}>
                  {policy.label}
                </option>
              ))}
            </optgroup>
          ) : null}
        </select>
      </label>
      <label className="flex items-center gap-1 text-xs text-muted-foreground">
        Cap
        <Input
          className="h-7 w-16"
          type="number"
          min="0"
          max="1000"
          step="1"
          value={context.fpsCap}
          onChange={(event) => context.setFpsCap(sanitizePreviewFpsCap(Number(event.target.value)))}
        />
      </label>
      <CheckpointStatusIndicator snapshot={snapshot} />
    </div>
  );
}

function videoAssetNeedsSoundtrack(project: AuthoringProject | null, assetId: string): boolean {
  if (!project) return false;
  if (isAudibleStageVideoAsset(project, assetId)) return true;
  for (const scene of Object.values(project.scenes)) {
    const events = (
      scene.data as { events?: Array<{ type?: string; video?: { $ref?: { id?: string } } }> }
    )?.events;
    if (!Array.isArray(events)) continue;
    for (const step of events) {
      if (step?.type === 'play-video' && step.video?.$ref?.id === assetId) return true;
    }
  }
  return false;
}

function PlayDeferredVideoWaitOverlay({
  snapshotStore,
  projectSessionId,
  project,
  previewControls,
  videoReadiness,
  onResetPlay,
}: {
  snapshotStore: RuntimeSnapshotStore;
  projectSessionId: string | null;
  project: AuthoringProject | null;
  previewControls: EnginePreviewControlsContext | null;
  videoReadiness: PlayVideoReadinessMode;
  onResetPlay: () => void;
}) {
  const { t } = useTranslation('workspace');
  const wait = useStore(snapshotStore, (state) => state.snapshot?.deferredVideoWait ?? null);
  const simulatedVideos = useStore(
    snapshotStore,
    (state) => state.snapshot?.simulatedVideos ?? null,
  );
  const [statuses, setStatuses] = useState<
    Record<
      string,
      {
        status: 'pending' | 'cancelled' | 'failed' | 'simulation-unavailable';
        message?: string;
      }
    >
  >({});
  const [recoveryNonce, setRecoveryNonce] = useState(0);
  const lastSessionGenerationRef = useRef<string | null>(null);

  const waitKey = JSON.stringify(wait);
  const simulatedKey = JSON.stringify(simulatedVideos ?? []);

  useEffect(() => {
    if (wait?.sessionGeneration) lastSessionGenerationRef.current = wait.sessionGeneration;
  }, [wait?.sessionGeneration]);

  useEffect(() => {
    // Debug snapshots can be republished during a long stage request.
    const demand = snapshotStore.getState().snapshot?.deferredVideoWait;
    if (
      !demand ||
      !projectSessionId ||
      !previewControls ||
      previewControls.connectionState !== 'ready'
    ) {
      setStatuses({});
      return undefined;
    }
    let active = true;
    let inFlight = false;
    const installed = new Set<string>();
    const { sessionGeneration, waitGeneration, assetIds } = demand;

    const checkAndInstall = async () => {
      if (!active || inFlight) return;
      inFlight = true;
      try {
        const nextStatuses: Record<
          string,
          {
            status: 'pending' | 'cancelled' | 'failed' | 'simulation-unavailable';
            message?: string;
          }
        > = {};
        for (const assetId of assetIds) {
          if (!active || installed.has(assetId)) continue;
          const result = await window.noveltea
            .nativeProjectStageRuntimeVideo(
              projectSessionId,
              assetId,
              videoAssetNeedsSoundtrack(project, assetId),
            )
            .catch((error: unknown) => ({
              status: 'failed' as const,
              message: error instanceof Error ? error.message : String(error),
            }));
          if (!active) return;
          if (result.status === 'ready') {
            installed.add(assetId);
            await previewControls.controller
              .installPreparedVideo(result.videoHandle, sessionGeneration, waitGeneration)
              .catch((error: unknown) => {
                if (!active) return;
                nextStatuses[assetId] = {
                  status: 'failed',
                  message: error instanceof Error ? error.message : String(error),
                };
                installed.delete(assetId);
              });
            continue;
          }
          if (videoReadiness === 'placeholder') {
            const asset = project?.assets[assetId];
            const assetData = asset?.data as
              | {
                  source?: { path?: string };
                  videoMarkers?: { id: string; timeMs: number }[];
                  videoMarkerOverrides?: {
                    locale: string;
                    markers: { id: string; timeMs: number }[];
                  }[];
                  contentHash?: string;
                }
              | undefined;
            const sourcePath = assetData?.source?.path;
            if (!sourcePath) {
              nextStatuses[assetId] = {
                status: 'simulation-unavailable',
                message: `Verified source metadata is unavailable for '${assetId}'.`,
              };
              continue;
            }
            const timing = await window.noveltea
              .probeVideoTimeline(projectSessionId, { assetId, sourcePath })
              .catch(() => null);
            if (!active) return;
            const built = buildPlaceholderVideoTiming({
              assetId,
              timing,
              defaultDimensions: project
                ? {
                    width: project.settings.display.referenceResolution.width,
                    height: project.settings.display.referenceResolution.height,
                  }
                : undefined,
              markers: assetData?.videoMarkers,
              markerOverrides: assetData?.videoMarkerOverrides,
              sourceRevision:
                assetData?.contentHash && /^sha256:[0-9a-f]{64}$/u.test(assetData.contentHash)
                  ? assetData.contentHash
                  : undefined,
            });
            if (!built.ok) {
              nextStatuses[assetId] = {
                status: 'simulation-unavailable',
                message: built.message,
              };
              continue;
            }
            installed.add(assetId);
            await previewControls.controller
              .installPlaceholderVideo(built.placeholderVideo, sessionGeneration, waitGeneration)
              .catch((error: unknown) => {
                if (!active) return;
                nextStatuses[assetId] = {
                  status: 'simulation-unavailable',
                  message: error instanceof Error ? error.message : String(error),
                };
                installed.delete(assetId);
              });
            continue;
          }
          nextStatuses[assetId] = {
            status: result.status,
            message: result.message,
          };
        }
        if (active) setStatuses(nextStatuses);
      } finally {
        inFlight = false;
      }
    };

    void checkAndInstall();
    const timer = window.setInterval(() => {
      void checkAndInstall();
    }, 400);
    const unsubscribe = window.noveltea.onVideoPreparationEvent?.(() => {
      void checkAndInstall();
    });

    return () => {
      active = false;
      window.clearInterval(timer);
      unsubscribe?.();
    };
  }, [
    waitKey,
    videoReadiness,
    projectSessionId,
    previewControls,
    project,
    recoveryNonce,
    snapshotStore,
  ]);

  useEffect(() => {
    const activeSimulated = snapshotStore.getState().snapshot?.simulatedVideos;
    if (
      !activeSimulated ||
      activeSimulated.length === 0 ||
      !projectSessionId ||
      !previewControls ||
      previewControls.connectionState !== 'ready'
    ) {
      return undefined;
    }
    let active = true;
    let inFlight = false;
    const promoted = new Set<string>();
    const promoteReady = async () => {
      if (!active || inFlight) return;
      inFlight = true;
      try {
        for (const assetId of activeSimulated) {
          if (!active || promoted.has(assetId)) continue;
          const result = await window.noveltea
            .nativeProjectStageRuntimeVideo(
              projectSessionId,
              assetId,
              videoAssetNeedsSoundtrack(project, assetId),
            )
            .catch(() => null);
          if (!active || !result || result.status !== 'ready') continue;
          let sessionGeneration = lastSessionGenerationRef.current;
          if (!sessionGeneration) {
            const handle = await previewControls.controller
              .requestPreviewPlayerHandle()
              .catch(() => null);
            if (handle) sessionGeneration = String(handle.sessionGeneration);
          }
          if (!active || !sessionGeneration) continue;
          promoted.add(assetId);
          await previewControls.controller
            .installPreparedVideo(result.videoHandle, sessionGeneration, '0')
            .catch(() => {
              promoted.delete(assetId);
            });
        }
      } finally {
        inFlight = false;
      }
    };
    void promoteReady();
    const timer = window.setInterval(() => {
      void promoteReady();
    }, 500);
    const unsubscribe = window.noveltea.onVideoPreparationEvent?.(() => {
      void promoteReady();
    });
    return () => {
      active = false;
      window.clearInterval(timer);
      unsubscribe?.();
    };
  }, [simulatedKey, projectSessionId, previewControls, project, snapshotStore]);

  const simulatedLabels =
    simulatedVideos && simulatedVideos.length > 0
      ? simulatedVideos.map((id) => project?.assets[id]?.label || id).join(', ')
      : '';
  const placeholderIndicator =
    simulatedVideos && simulatedVideos.length > 0 ? (
      <div className="pointer-events-none absolute top-14 left-4 z-10 flex items-center">
        <div
          role="status"
          data-testid="play-video-placeholder-indicator"
          className="rounded-md border border-amber-500/50 bg-background/95 px-2.5 py-1 text-xs font-medium text-amber-700 shadow-sm dark:text-amber-300"
        >
          {t('preview.videoDemandWait.simulatingBadge', { clips: simulatedLabels })}
        </div>
      </div>
    ) : null;

  if (!wait || wait.assetIds.length === 0) return placeholderIndicator;

  const clipLabels = wait.assetIds.map((id) => project?.assets[id]?.label || id).join(', ');
  const simulationUnavailableEntries = wait.assetIds
    .map((id) => ({ id, state: statuses[id] }))
    .filter((entry) => entry.state?.status === 'simulation-unavailable');
  const failedEntries = wait.assetIds
    .map((id) => ({ id, state: statuses[id] }))
    .filter((entry) => entry.state?.status === 'failed');
  const cancelledEntries = wait.assetIds
    .map((id) => ({ id, state: statuses[id] }))
    .filter((entry) => entry.state?.status === 'cancelled');

  const overlayState =
    simulationUnavailableEntries.length > 0
      ? 'simulation-unavailable'
      : failedEntries.length > 0
        ? 'failed'
        : cancelledEntries.length > 0
          ? 'cancelled'
          : 'waiting';
  const failureReason =
    simulationUnavailableEntries[0]?.state?.message ?? failedEntries[0]?.state?.message ?? '';

  const openBackgroundTasks = () => {
    const store = useBottomPanelStore.getState();
    store.setActivePanelId('background-tasks');
    store.setVisible(true);
  };

  const handleResume = () => {
    if (!projectSessionId) return;
    void Promise.allSettled(
      cancelledEntries.map((entry) =>
        window.noveltea.resumeVideoPreparation(projectSessionId, entry.id),
      ),
    ).finally(() => setRecoveryNonce((value) => value + 1));
  };

  const handleRetry = () => {
    if (!projectSessionId) return;
    void Promise.allSettled(
      failedEntries.map((entry) =>
        window.noveltea.retryVideoPreparation(projectSessionId, entry.id),
      ),
    ).finally(() => setRecoveryNonce((value) => value + 1));
  };

  return (
    <>
      {placeholderIndicator}
      <div className="pointer-events-none absolute inset-x-4 top-14 bottom-4 z-10 flex items-center justify-center">
        <div
          role={overlayState === 'waiting' ? 'status' : 'alert'}
          data-testid="play-video-demand-wait"
          data-state={overlayState}
          className={`pointer-events-auto w-full max-w-md rounded-md border bg-background/95 p-4 text-center text-xs shadow-md ${
            overlayState === 'failed' || overlayState === 'simulation-unavailable'
              ? 'border-destructive/50'
              : overlayState === 'cancelled'
                ? 'border-amber-500/50'
                : ''
          }`}
        >
          <p
            className={`font-medium ${
              overlayState === 'failed' || overlayState === 'simulation-unavailable'
                ? 'text-destructive'
                : overlayState === 'cancelled'
                  ? 'text-amber-600 dark:text-amber-400'
                  : 'text-foreground'
            }`}
          >
            {overlayState === 'simulation-unavailable'
              ? t('preview.videoDemandWait.simulationUnavailableTitle')
              : overlayState === 'failed'
                ? t('preview.videoDemandWait.failedTitle')
                : overlayState === 'cancelled'
                  ? t('preview.videoDemandWait.cancelledTitle')
                  : t('preview.videoDemandWait.waitingTitle')}
          </p>
          <p className="mt-1 break-words text-muted-foreground">
            {overlayState === 'simulation-unavailable'
              ? t('preview.videoDemandWait.simulationUnavailableDescription', {
                  clips: clipLabels,
                  reason: failureReason,
                })
              : overlayState === 'failed'
                ? t('preview.videoDemandWait.failedDescription', {
                    clips: clipLabels,
                    reason: failureReason,
                  })
                : overlayState === 'cancelled'
                  ? t('preview.videoDemandWait.cancelledDescription', { clips: clipLabels })
                  : t('preview.videoDemandWait.waitingDescription', { clips: clipLabels })}
          </p>
          <div className="mt-3 flex flex-wrap items-center justify-center gap-2">
            {overlayState === 'cancelled' ? (
              <Button size="sm" variant="default" onClick={handleResume}>
                {t('preview.videoDemandWait.resumeAction')}
              </Button>
            ) : null}
            {overlayState === 'failed' ? (
              <Button size="sm" variant="default" onClick={handleRetry}>
                {t('preview.videoDemandWait.retryAction')}
              </Button>
            ) : null}
            <Button size="sm" variant="outline" onClick={openBackgroundTasks}>
              {t('preview.videoDemandWait.openBackgroundTasks')}
            </Button>
            <Button size="sm" variant="ghost" onClick={onResetPlay}>
              {t('preview.videoDemandWait.resetPlay')}
            </Button>
          </div>
        </div>
      </div>
    </>
  );
}

export function FullGamePreviewEditor({
  tab = buildFullGamePreviewTab(),
}: Partial<WorkbenchEditorProps> = {}) {
  const projectDocument = useProjectStore((state) => state.document);
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const nativeWorkingRevision = useCommandStore((state) => state.nativeWorkingRevision);
  const pendingInputEntries = usePendingInputStore((state) => state.entriesBySaveUnitId);
  const project = useMemo(
    () => (isAuthoringProjectView(projectDocument) ? projectDocument : null),
    [projectDocument],
  );
  const executeCommand = projectEdits.execute;
  const openTab = useWorkbenchStore((store) => store.openTab);
  const restoredAssetMemory = (() => {
    const savedState = useWorkbenchTabStateStore.getState().tabStatesById[tab.id];
    return savedState ? parseFullGamePreviewTabState(savedState) : null;
  })();
  const [assetMemoryTarget, setAssetMemoryTarget] = useState<EnginePreviewAssetMemoryTarget>(
    restoredAssetMemory?.assetMemoryTarget ?? 'desktop',
  );
  const [assetMemory, setAssetMemory] = useState<AssetMemoryProfile>(
    restoredAssetMemory?.assetMemory ?? { kind: 'builtin', preset: 'balanced' },
  );
  const [, setState] = useState<FullGamePreviewState>({ eventLog: [] });
  // Live inspection must not rerender the preview host or its transport on each heartbeat.
  const [snapshotStore] = useState(() =>
    createStore<{ snapshot: RuntimeDebugSnapshot | null }>(() => ({ snapshot: null })),
  );
  const [compiledProjectState, setCompiledProjectState] =
    useState<FullGamePreviewCompiledProjectState>({
      loadedSourceFingerprint: null,
      currentSourceFingerprint: null,
      freshness: 'not-loaded',
    });
  const [mode, setMode] = useState<FullGamePreviewMode>('debug');
  const [playVideoQuality, setPlayVideoQuality] = useState<'editor' | 'export'>('editor');
  const [playVideoReadiness, setPlayVideoReadiness] = useState<PlayVideoReadinessMode>(
    DEFAULT_PLAY_VIDEO_READINESS_MODE,
  );
  const [previewCapabilities, setPreviewCapabilities] = useState<string[]>([]);
  const [devtoolsSnapshot, setDevtoolsSnapshot] = useState<DevtoolsSnapshot | null>(null);
  const [previewControls, setPreviewControls] = useState<EnginePreviewControlsContext | null>(null);
  const [previewReadyGeneration, setPreviewReadyGeneration] = useState(0);
  const [recorderDraft, setRecorderDraft] = useState<RecordedTestDraft>({
    mode: 'idle',
    actions: [],
    traceEvents: [],
  });
  const [targetTestId, setTargetTestId] = useState('');

  useWorkbenchEditorTabState<FullGamePreviewTabState>(
    tab.id,
    useMemo(
      () => ({
        schema: FULL_GAME_PREVIEW_TAB_STATE_SCHEMA,
        captureTabState: () => ({
          schema: FULL_GAME_PREVIEW_TAB_STATE_SCHEMA,
          payload: { assetMemoryTarget, assetMemory },
        }),
        restoreTabState: (savedState: FullGamePreviewTabState) => {
          const parsed = parseFullGamePreviewTabState(savedState);
          if (!parsed) return;
          setAssetMemoryTarget(parsed.assetMemoryTarget);
          setAssetMemory(parsed.assetMemory);
        },
      }),
      [assetMemory, assetMemoryTarget],
    ),
  );

  useEffect(() => {
    if (
      assetMemory.kind === 'policy' &&
      !project?.export.assetMemoryPolicies.some((policy) => policy.id === assetMemory.policyId)
    ) {
      setAssetMemory({ kind: 'builtin', preset: 'balanced' });
    }
  }, [assetMemory, project?.export.assetMemoryPolicies]);

  const effectiveAssetMemoryPolicy = useMemo(() => {
    const target = assetMemoryTarget === 'desktop' ? 'linux' : assetMemoryTarget;
    try {
      return resolveAssetMemoryPolicy(
        target,
        assetMemory,
        project?.export.assetMemoryPolicies ?? [],
      );
    } catch {
      return resolveAssetMemoryPolicy(target, { kind: 'builtin', preset: 'balanced' });
    }
  }, [assetMemory, assetMemoryTarget, project?.export.assetMemoryPolicies]);
  const assetMemoryDisplayName =
    assetMemory.kind === 'builtin'
      ? assetMemory.preset[0]!.toUpperCase() + assetMemory.preset.slice(1)
      : (project?.export.assetMemoryPolicies.find((policy) => policy.id === assetMemory.policyId)
          ?.label ?? 'Balanced');
  useEffect(() => {
    useAssetProfilerStore.getState().setSimulationPolicy({
      target: assetMemoryTarget,
      label: assetMemoryDisplayName,
    });
    return () => useAssetProfilerStore.getState().setSimulationPolicy(null);
  }, [assetMemoryDisplayName, assetMemoryTarget]);
  const controlsRef = useRef<EnginePreviewControlsContext | null>(null);
  // A preparation effect owns one reference and each in-flight widget load
  // owns another. Edits retire the preparation, not its active transfer.
  const runtimeLeases = useRef(new Map<string, { sessionId: string; references: number }>());
  const releaseRuntimeLease = useCallback((handle: string) => {
    const lease = runtimeLeases.current.get(handle);
    if (!lease || --lease.references > 0) return;
    runtimeLeases.current.delete(handle);
    void window.noveltea
      .nativeProjectReleaseRuntime(lease.sessionId, handle)
      .catch(() => undefined);
  }, []);
  const bootstrappedReadyGenerationRef = useRef(0);
  const bootstrapAttemptRef = useRef<{
    generation: number;
    handle: string;
    pending: boolean;
  } | null>(null);
  const [bootstrapSettled, setBootstrapSettled] = useState(0);
  const staleWarningFingerprintRef = useRef<string | null>(null);
  const [exportedCompiledProject, setExportedCompiledProject] = useState<
    Awaited<ReturnType<typeof compiledProjectDiagnosticEntries>>
  >({
    ok: false,
    artifactHandle: null,
    sourceFingerprint: null,
    blockers: [],
    entries: [],
  });
  const [compiledProjectPreparationPending, setCompiledProjectPreparationPending] = useState(true);
  const latestRuntimeFingerprintRef = useRef(exportedCompiledProject.sourceFingerprint);
  latestRuntimeFingerprintRef.current = exportedCompiledProject.sourceFingerprint;
  const [preparationAttempt, setPreparationAttempt] = useState(0);
  const [runtimeLoadError, setRuntimeLoadError] = useState<string | null>(null);
  const [admissionWaitExpired, setAdmissionWaitExpired] = useState(false);
  useEffect(() => {
    if (!projectSessionId || nativeWorkingRevision !== null) {
      setAdmissionWaitExpired(false);
      return undefined;
    }
    const timeout = window.setTimeout(() => setAdmissionWaitExpired(true), 5000);
    return () => window.clearTimeout(timeout);
  }, [nativeWorkingRevision, projectSessionId]);
  const activeShaderVariant = previewControls?.activeShaderVariant ?? null;
  useEffect(() => {
    if (
      !activeShaderVariant ||
      (projectSessionId && nativeWorkingRevision === null && !admissionWaitExpired)
    ) {
      // Project admission and the preview renderer can become ready in either
      // order. Do not attempt runtime preparation until the native working
      // revision is available; subscribe so admission wakes Play automatically.
      setCompiledProjectPreparationPending(true);
      return undefined;
    }
    let current = true;
    let lease: string | null = null;
    const release = (handle: string) => {
      if (projectSessionId)
        void window.noveltea
          .nativeProjectReleaseRuntime(projectSessionId, handle)
          .catch(() => undefined);
    };
    setCompiledProjectPreparationPending(true);
    void compiledProjectDiagnosticEntries(
      project,
      pendingInputEntries,
      projectSessionId,
      activeShaderVariant,
      playVideoQuality,
    )
      .then((result) => {
        if (!current) {
          if (result.artifactHandle) release(result.artifactHandle);
          return;
        }
        lease = result.artifactHandle;
        if (lease && projectSessionId)
          runtimeLeases.current.set(lease, { sessionId: projectSessionId, references: 1 });
        setExportedCompiledProject(result);
        setCompiledProjectPreparationPending(false);
        if (!result.ok && (result.blockers.length > 0 || result.entries.length > 0)) {
          const primaryBlocker = result.blockers[0];
          const entry = primaryBlocker
            ? {
                label: primaryBlocker.message,
                detail: primaryBlocker.path,
                severity: primaryBlocker.severity,
              }
            : result.entries[0]!;
          usePreviewManagerStore.getState().recordPreviewDiagnostic({
            sessionId: PRIMARY_PREVIEW_SESSION_ID,
            target: { kind: 'runtime', collection: 'project', entityId: 'project' },
            severity: entry.severity === 'info' ? 'warning' : entry.severity,
            source: 'manager',
            message: [entry.label, entry.detail].filter(Boolean).join(': '),
            path: primaryBlocker?.path,
          });
        }
      })
      .catch((error: unknown) => {
        if (!current) return;
        const message = error instanceof Error ? error.message : String(error);
        setExportedCompiledProject({
          ok: false,
          artifactHandle: null,
          sourceFingerprint: null,
          blockers: [],
          entries: [{ label: 'Runtime preparation failed', detail: message, severity: 'error' }],
        });
        setCompiledProjectPreparationPending(false);
        usePreviewManagerStore.getState().recordPreviewDiagnostic({
          sessionId: PRIMARY_PREVIEW_SESSION_ID,
          target: { kind: 'runtime', collection: 'project', entityId: 'project' },
          source: 'manager',
          severity: 'error',
          message: `Runtime preparation failed: ${message}`,
        });
      });
    return () => {
      current = false;
      if (lease) releaseRuntimeLease(lease);
    };
  }, [
    activeShaderVariant,
    admissionWaitExpired,
    nativeWorkingRevision,
    project,
    pendingInputEntries,
    projectSessionId,
    playVideoQuality,
    preparationAttempt,
    releaseRuntimeLease,
  ]);
  const canReloadLatestProject =
    !compiledProjectPreparationPending &&
    exportedCompiledProject.ok &&
    !!exportedCompiledProject.artifactHandle;
  const showPlayStartupWaiting =
    compiledProjectPreparationPending &&
    compiledProjectState.loadedSourceFingerprint === null &&
    !!activeShaderVariant;
  const showPlayStartupFailure =
    runtimeLoadError !== null ||
    (!compiledProjectPreparationPending &&
      compiledProjectState.loadedSourceFingerprint === null &&
      !canReloadLatestProject);
  const primaryPlayBlocker = exportedCompiledProject.blockers[0];
  const primaryPlayEntry = exportedCompiledProject.entries[0];
  const playStartupFailureMessage =
    runtimeLoadError ??
    (primaryPlayBlocker
      ? primaryPlayBlocker.path
        ? `${primaryPlayBlocker.message} (${primaryPlayBlocker.path})`
        : primaryPlayBlocker.message
      : primaryPlayEntry
        ? primaryPlayEntry.label === 'Runtime preparation failed' && primaryPlayEntry.detail
          ? primaryPlayEntry.detail
          : primaryPlayEntry.detail
            ? `${primaryPlayEntry.label} (${primaryPlayEntry.detail})`
            : primaryPlayEntry.label
        : 'The Project could not be prepared for Play.');

  const { notifyProjectReplaced: notifyAssetProfilerProjectReplaced } = useAssetProfilerPolling({
    controls: previewControls,
    supported: previewCapabilities.includes('asset-profiler-v1'),
  });

  const handlePreviewControlsChange = useCallback(
    (context: EnginePreviewControlsContext | null) => {
      controlsRef.current = context;
      setPreviewControls(context);
      if (!context) setPreviewCapabilities([]);
    },
    [],
  );

  useEffect(() => {
    if (
      !previewControls ||
      previewControls.connectionState !== 'ready' ||
      !previewControls.activeShaderVariant
    )
      return;
    void previewControls.controller
      .setEngineSettings({
        assetMemoryPolicy: {
          target: assetMemoryTarget,
          preset: effectiveAssetMemoryPolicy.preset,
          preparedCpuBytes: effectiveAssetMemoryPolicy.preparedCpuBytes,
          gpuBytes: effectiveAssetMemoryPolicy.gpuBytes,
          audioBytes: effectiveAssetMemoryPolicy.audioBytes,
          temporaryBytes: effectiveAssetMemoryPolicy.temporaryBytes,
          warmPreparedCpuBytes: effectiveAssetMemoryPolicy.warmPreparedCpuBytes,
          warmGpuBytes: effectiveAssetMemoryPolicy.warmGpuBytes,
          warmAudioBytes: effectiveAssetMemoryPolicy.warmAudioBytes,
        },
      })
      .catch((error: Error) => {
        setState((current) => ({
          ...current,
          eventLog: addLogEntry(current.eventLog, {
            label: `Asset memory policy was not applied: ${error.message}`,
            severity: 'warning',
          }),
        }));
      });
  }, [
    assetMemoryDisplayName,
    assetMemoryTarget,
    effectiveAssetMemoryPolicy.audioBytes,
    effectiveAssetMemoryPolicy.gpuBytes,
    effectiveAssetMemoryPolicy.preparedCpuBytes,
    effectiveAssetMemoryPolicy.warmAudioBytes,
    effectiveAssetMemoryPolicy.warmGpuBytes,
    effectiveAssetMemoryPolicy.warmPreparedCpuBytes,
    effectiveAssetMemoryPolicy.preset,
    effectiveAssetMemoryPolicy.temporaryBytes,
    previewControls,
  ]);

  useEffect(() => {
    if (!targetTestId.trim() && recorderDraft.savedTestId)
      setTargetTestId(recorderDraft.savedTestId);
  }, [recorderDraft.savedTestId, targetTestId]);

  const requestDebugSnapshot = useCallback(
    (context: EnginePreviewControlsContext | null) => {
      if (!context) return;
      void context.controller.requestRuntimeDebugSnapshot().catch((error: Error) => {
        // The widget can acknowledge a project load before the runtime has
        // published its first snapshot. Surface that failed bootstrap here,
        // not only in the hidden runtime log or on the next canvas click.
        if (error.message.includes('Runtime debug snapshot is unavailable')) {
          setRuntimeLoadError(error.message);
          usePreviewManagerStore.getState().recordPreviewDiagnostic({
            sessionId: PRIMARY_PREVIEW_SESSION_ID,
            target: { kind: 'runtime', collection: 'project', entityId: 'project' },
            severity: 'error',
            source: 'manager',
            message: error.message,
          });
        }
        setState((current) => ({
          ...current,
          eventLog: addLogEntry(current.eventLog, { label: error.message, severity: 'error' }),
        }));
      });
      if (previewCapabilities.includes('devtools-snapshot-v1')) {
        void context.controller.requestDevtoolsSnapshot().catch((error: Error) => {
          setState((current) => ({
            ...current,
            eventLog: addLogEntry(current.eventLog, { label: error.message, severity: 'error' }),
          }));
        });
      }
    },
    [previewCapabilities],
  );

  const loadCompiledProjectIntoPreview = useCallback(
    async (context: EnginePreviewControlsContext | null = controlsRef.current) => {
      if (!context) return false;
      const exported = exportedCompiledProject;
      if (!exported.ok || !exported.artifactHandle) {
        setState((current) => ({
          ...current,
          eventLog: exported.entries.reduce(
            (entries, entry) => addLogEntry(entries, entry),
            addLogEntry(current.eventLog, {
              label: 'Runtime project not loaded',
              severity: 'warning',
            }),
          ),
        }));
        return false;
      }
      const handle = exported.artifactHandle;
      const lease = runtimeLeases.current.get(handle);
      if (!lease) return false;
      lease.references++;
      setRuntimeLoadError(null);
      try {
        await context.controller.loadCompiledProject(handle);
      } finally {
        releaseRuntimeLease(handle);
      }
      if (controlsRef.current?.controller !== context.controller) return false;
      usePreviewManagerStore.getState().clearPreviewDiagnosticsForTarget({
        kind: 'runtime',
        collection: 'project',
        entityId: 'project',
      });
      notifyAssetProfilerProjectReplaced();
      const currentFingerprint = latestRuntimeFingerprintRef.current;
      setCompiledProjectState({
        loadedSourceFingerprint: exported.sourceFingerprint,
        currentSourceFingerprint: currentFingerprint,
        freshness: !exported.sourceFingerprint
          ? 'not-loaded'
          : exported.sourceFingerprint === currentFingerprint
            ? 'fresh'
            : 'stale',
      });
      staleWarningFingerprintRef.current = null;
      setState((current) => ({
        ...current,
        eventLog: exported.entries.reduce(
          (entries, entry) => addLogEntry(entries, entry),
          addLogEntry(current.eventLog, {
            label: 'Runtime project loaded for Play tab',
            detail: project?.project.name,
            severity: exported.entries.length > 0 ? 'warning' : 'info',
          }),
        ),
      }));
      return true;
    },
    [
      exportedCompiledProject,
      notifyAssetProfilerProjectReplaced,
      project?.project.name,
      releaseRuntimeLease,
    ],
  );

  const replayActions = useCallback(
    (actions: RecordedRuntimeAction[], successMode: RecordedTestDraft['mode'] = 'idle') => {
      const context = controlsRef.current;
      if (!context) {
        setRecorderDraft((current) => ({
          ...current,
          mode: 'failed',
          replayError: 'Engine preview is not connected.',
        }));
        return;
      }

      const replay = async () => {
        await context.controller.runtimeReset();
        for (const action of actions) {
          await executeRecordedAction(action, context);
        }
        await context.controller.requestRuntimeDebugSnapshot();
      };

      setRecorderDraft((current) => ({ ...current, mode: 'replaying', replayError: undefined }));
      setState((current) => ({
        ...current,
        eventLog: addLogEntry(current.eventLog, {
          label: `Replaying ${actions.length} recorded action${actions.length === 1 ? '' : 's'}`,
          severity: 'info',
        }),
      }));
      context.sendRuntimeCommand(
        replay()
          .then(() => {
            setRecorderDraft((current) => ({
              ...current,
              mode: successMode,
              replayError: undefined,
            }));
          })
          .catch((error: Error) => {
            setRecorderDraft((current) => ({
              ...current,
              mode: 'failed',
              replayError: error.message,
              traceEvents: addTraceEvent(current.traceEvents, {
                label: 'Replay failed',
                detail: error.message,
                severity: 'error',
              }),
            }));
            throw error;
          }),
        'Replay recorded actions',
      );
    },
    [],
  );

  const handleRuntimeCommand = useCallback(
    (command: RuntimeCommandFactory, label: string, options: RuntimeCommandOptions = {}) => {
      setState((current) => ({
        ...current,
        eventLog: addLogEntry(current.eventLog, { label, severity: 'info' }),
      }));
      const recordedAction = options.recordedAction;
      controlsRef.current?.sendRuntimeCommand(
        command().then(() => {
          if (recordedAction) {
            setRecorderDraft((current) => {
              if (current.mode !== 'recording') return current;
              return {
                ...current,
                actions: [...current.actions, recordedAction],
                replayError: undefined,
                traceEvents: addTraceEvent(current.traceEvents, {
                  label: `Recorded ${recordedActionLabel(recordedAction)}`,
                  detail: stringifyValue(recordedAction.input),
                  severity: 'info',
                }),
              };
            });
          }
          return requestDebugSnapshot(controlsRef.current);
        }),
        label,
      );
    },
    [requestDebugSnapshot],
  );

  const handlePreviewMessage = useCallback(
    (message: PreviewToEditorMessage) => {
      if (message.type === 'ready' || message.type === 'capabilities') {
        setPreviewCapabilities(message.capabilities);
      }
      if (message.type === 'devtools-snapshot') setDevtoolsSnapshot(message.snapshot);
      if (message.type === 'runtime-debug-snapshot') {
        setRuntimeLoadError(null);
        if (compiledProjectState.loadedSourceFingerprint !== null) {
          usePreviewManagerStore.getState().clearPreviewDiagnosticsForTarget({
            kind: 'runtime',
            collection: 'project',
            entityId: 'project',
          });
        }
      }
      if (message.type === 'ready') {
        setDevtoolsSnapshot(null);
        setPreviewReadyGeneration((current) => current + 1);
      }
      const logEntry = previewMessageLabel(message);
      // FPS, command acknowledgements, and unrelated telemetry do not
      // change this inspector's state. Avoid scheduling a full Play render.
      if (message.type === 'runtime-debug-snapshot') {
        snapshotStore.setState({ snapshot: message.snapshot });
      } else if (message.type === 'runtime-fast-forward-result') {
        snapshotStore.setState({ snapshot: message.result.finalSnapshot });
      }
      if (logEntry) {
        setState((current) => ({
          ...current,
          eventLog: addLogEntry(current.eventLog, logEntry),
        }));
      }
      if (logEntry) {
        setRecorderDraft((current) => {
          if (current.mode === 'idle' && current.actions.length === 0) return current;
          return { ...current, traceEvents: addTraceEvent(current.traceEvents, logEntry) };
        });
      }
      if (
        compiledProjectState.loadedSourceFingerprint !== null &&
        (message.type === 'preview-interacted' ||
          message.type === 'object-clicked' ||
          message.type === 'preview-object-selected')
      ) {
        requestDebugSnapshot(controlsRef.current);
      }
    },
    [compiledProjectState.loadedSourceFingerprint, requestDebugSnapshot, snapshotStore],
  );

  useEffect(() => {
    if (
      !previewControls ||
      previewControls.connectionState !== 'ready' ||
      compiledProjectPreparationPending ||
      previewReadyGeneration === 0
    ) {
      return;
    }

    const runtimeAlreadyLoaded = compiledProjectState.loadedSourceFingerprint !== null;
    if (runtimeAlreadyLoaded && bootstrappedReadyGenerationRef.current >= previewReadyGeneration) {
      return;
    }

    if (!runtimeAlreadyLoaded && !canReloadLatestProject) {
      bootstrappedReadyGenerationRef.current = previewReadyGeneration;
      return;
    }
    const handle = exportedCompiledProject.artifactHandle;
    if (!handle) return;
    const previous = bootstrapAttemptRef.current;
    if (
      previous?.generation === previewReadyGeneration &&
      (previous.pending || previous.handle === handle)
    )
      return;
    const attempt = { generation: previewReadyGeneration, handle, pending: true };
    bootstrapAttemptRef.current = attempt;

    bootstrappedReadyGenerationRef.current = previewReadyGeneration;
    let cancelled = false;
    void loadCompiledProjectIntoPreview(previewControls)
      .then((loaded) => {
        if (!cancelled && loaded) requestDebugSnapshot(previewControls);
      })
      .catch((error: Error) => {
        if (cancelled) return;
        setRuntimeLoadError(error.message);
        usePreviewManagerStore.getState().recordPreviewDiagnostic({
          sessionId: PRIMARY_PREVIEW_SESSION_ID,
          target: { kind: 'runtime', collection: 'project', entityId: 'project' },
          severity: 'error',
          source: 'manager',
          message: `Runtime project failed to load: ${error.message}`,
        });
        setState((current) => ({
          ...current,
          eventLog: addLogEntry(current.eventLog, { label: error.message, severity: 'error' }),
        }));
      })
      .finally(() => {
        attempt.pending = false;
        if (bootstrapAttemptRef.current === attempt) setBootstrapSettled((value) => value + 1);
      });

    return () => {
      cancelled = true;
    };
  }, [
    loadCompiledProjectIntoPreview,
    canReloadLatestProject,
    compiledProjectPreparationPending,
    compiledProjectState.loadedSourceFingerprint,
    previewControls,
    previewReadyGeneration,
    requestDebugSnapshot,
    exportedCompiledProject.artifactHandle,
    bootstrapSettled,
  ]);

  useEffect(() => {
    setCompiledProjectState((current) => {
      const freshness =
        current.loadedSourceFingerprint === null
          ? 'not-loaded'
          : exportedCompiledProject.blockers.length === 0 &&
              exportedCompiledProject.sourceFingerprint === current.loadedSourceFingerprint
            ? 'fresh'
            : 'stale';
      return {
        ...current,
        currentSourceFingerprint: exportedCompiledProject.sourceFingerprint,
        freshness,
      };
    });
  }, [exportedCompiledProject.blockers.length, exportedCompiledProject.sourceFingerprint]);

  useEffect(() => {
    if (compiledProjectState.freshness !== 'stale') return;
    const warningFingerprint = `${compiledProjectState.currentSourceFingerprint ?? 'none'}:${exportedCompiledProject.blockers.map((item) => `${item.code}:${item.path}`).join('|')}`;
    if (staleWarningFingerprintRef.current === warningFingerprint) return;
    staleWarningFingerprintRef.current = warningFingerprint;
    setState((current) => ({
      ...current,
      eventLog: addLogEntry(current.eventLog, {
        label: 'Project changed since this Play session was loaded',
        detail:
          exportedCompiledProject.blockers.length > 0
            ? 'The running game remains on the last valid runtime snapshot because the current project is blocked.'
            : 'The running game is using an older runtime snapshot.',
        severity: 'warning',
      }),
    }));
  }, [
    compiledProjectState.currentSourceFingerprint,
    compiledProjectState.freshness,
    exportedCompiledProject.blockers,
  ]);

  const reloadLatestCompiledProject = useCallback(
    (context: EnginePreviewControlsContext | null = controlsRef.current) => {
      if (!context || !canReloadLatestProject) return;
      void loadCompiledProjectIntoPreview(context)
        .then((loaded) => {
          if (loaded) requestDebugSnapshot(context);
        })
        .catch((error: Error) => {
          setState((current) => ({
            ...current,
            eventLog: addLogEntry(current.eventLog, { label: error.message, severity: 'error' }),
          }));
        });
    },
    [canReloadLatestProject, loadCompiledProjectIntoPreview, requestDebugSnapshot],
  );

  const startRecording = useCallback(() => {
    setMode('recording');
    setRecorderDraft((current) => ({
      mode: 'recording',
      actions: current.mode === 'idle' ? [] : current.actions,
      traceEvents: addTraceEvent(current.traceEvents, {
        label: 'Recording started',
        severity: 'info',
      }),
      replayError: undefined,
    }));
    requestDebugSnapshot(controlsRef.current);
  }, [requestDebugSnapshot]);

  const stopRecording = useCallback(() => {
    setRecorderDraft((current) => ({
      ...current,
      mode: 'idle',
      traceEvents: addTraceEvent(current.traceEvents, {
        label: 'Recording stopped',
        severity: 'info',
      }),
    }));
  }, []);

  const clearRecording = useCallback(() => {
    setRecorderDraft({ mode: 'idle', actions: [], traceEvents: [] });
  }, []);

  const undoLastRecordedAction = useCallback(() => {
    const actions = recorderDraft.actions.slice(0, -1);
    setRecorderDraft((current) => {
      return {
        ...current,
        actions,
        traceEvents: addTraceEvent(current.traceEvents, {
          label: 'Undo last recorded action',
          detail: `${actions.length} action${actions.length === 1 ? '' : 's'} remain`,
          severity: 'info',
        }),
        replayError: undefined,
      };
    });
    replayActions(actions, recorderDraft.mode === 'recording' ? 'recording' : 'idle');
  }, [recorderDraft.actions, recorderDraft.mode, replayActions]);

  const replayRecording = useCallback(() => {
    replayActions(recorderDraft.actions, 'idle');
  }, [recorderDraft.actions, replayActions]);

  const saveRecordingAsNewTest = useCallback(async () => {
    const testId = nextRecordedTestId(project);
    const label = `Recorded Test ${new Date().toLocaleString()}`;
    const conversion = recordedTestDraftToTestData(recorderDraft, { label });
    if (!conversion.ok) {
      const message =
        conversion.diagnostics[0] ?? 'Recording has no saveable runtime semantic actions.';
      setRecorderDraft((current) => ({ ...current, saveError: message }));
      return;
    }
    const result = await executeCommand({
      type: 'entity.createRecord',
      label: `Create recorded test ${testId}`,
      payload: { collection: 'tests', entityId: testId, label, data: conversion.data },
      ...MUTATION_SURFACE_ATTRIBUTIONS.playRecorderTests,
    });
    const failure = result.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
    if (failure) {
      setRecorderDraft((current) => ({ ...current, saveError: failure.message }));
      return;
    }
    setTargetTestId(testId);
    setRecorderDraft((current) => ({
      ...current,
      savedTestId: testId,
      saveError: undefined,
      traceEvents: addTraceEvent(current.traceEvents, {
        label: `Saved recording as ${testId}`,
        detail: conversion.diagnostics.join('\n') || undefined,
        severity: conversion.skippedActionCount > 0 ? 'warning' : 'info',
      }),
    }));
    openTab(buildTestDetailTabForRecord(testId, label));
  }, [executeCommand, openTab, project, recorderDraft]);

  const applyRecordingToExistingTest = useCallback(async () => {
    const testId = normalizeTestId(targetTestId);
    if (!testId) {
      setRecorderDraft((current) => ({
        ...current,
        saveError: 'Enter an existing test id first.',
      }));
      return;
    }
    const record = project?.tests[testId];
    if (!record) {
      setRecorderDraft((current) => ({
        ...current,
        saveError: `Test '${testId}' does not exist.`,
      }));
      return;
    }
    const label = record.label || testId;
    const conversion = recordedTestDraftToTestData(recorderDraft, {
      label,
      base: parseTestData(record.data) ?? undefined,
    });
    if (!conversion.ok) {
      const message =
        conversion.diagnostics[0] ?? 'Recording has no saveable runtime semantic actions.';
      setRecorderDraft((current) => ({ ...current, saveError: message }));
      return;
    }
    const result = await executeCommand({
      type: 'test.replaceData',
      label: `Apply recording to ${testId}`,
      payload: { testId, data: conversion.data },
      ...MUTATION_SURFACE_ATTRIBUTIONS.playRecorderTests,
    });
    const failure = result.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
    if (failure) {
      setRecorderDraft((current) => ({ ...current, saveError: failure.message }));
      return;
    }
    setTargetTestId(testId);
    setRecorderDraft((current) => ({
      ...current,
      savedTestId: testId,
      saveError: undefined,
      traceEvents: addTraceEvent(current.traceEvents, {
        label: `Applied recording to ${testId}`,
        detail: conversion.diagnostics.join('\n') || undefined,
        severity: conversion.skippedActionCount > 0 ? 'warning' : 'info',
      }),
    }));
    openTab(buildTestDetailTabForRecord(testId, label));
  }, [executeCommand, openTab, project, recorderDraft, targetTestId]);

  const openSavedTest = useCallback(() => {
    const testId = recorderDraft.savedTestId;
    if (!testId) return;
    const record = project?.tests[testId];
    openTab(buildTestDetailTabForRecord(testId, record?.label || testId));
  }, [openTab, project, recorderDraft.savedTestId]);

  return (
    <Group orientation="horizontal" className="h-full min-h-0 bg-background">
      <ResizePanel id="full-game-preview-canvas" minSize="420px">
        <div className="relative h-full min-w-0">
          <EnginePreview
            audioEnabled
            previewActivityRefreshOnVisible={
              compiledProjectState.loadedSourceFingerprint ? 'runtime-debug' : 'none'
            }
            onPreviewMessage={handlePreviewMessage}
            onControlsContextChange={handlePreviewControlsChange}
            renderControls={(context) => {
              return (
                <FullGamePreviewTransportBar
                  context={context}
                  playerSupported={previewCapabilities.includes('preview-player-v1')}
                  playerGeneration={`${projectSessionId}:${previewReadyGeneration}:${compiledProjectState.loadedSourceFingerprint}`}
                  compiledProjectState={compiledProjectState}
                  project={project}
                  snapshotStore={snapshotStore}
                  onRuntimeCommand={handleRuntimeCommand}
                  runtimeBlockers={exportedCompiledProject.blockers}
                  assetMemoryTarget={assetMemoryTarget}
                  assetMemory={assetMemory}
                  onAssetMemoryTargetChange={setAssetMemoryTarget}
                  onAssetMemoryChange={setAssetMemory}
                  videoQuality={playVideoQuality}
                  onVideoQualityChange={setPlayVideoQuality}
                  videoReadiness={playVideoReadiness}
                  onVideoReadinessChange={setPlayVideoReadiness}
                />
              );
            }}
          />
          {showPlayStartupWaiting && !showPlayStartupFailure ? (
            <div className="pointer-events-none absolute inset-x-4 top-14 bottom-4 z-10 flex items-center justify-center">
              <div
                role="status"
                className="w-full max-w-md rounded-md border bg-background/95 px-4 py-3 text-center text-xs text-muted-foreground shadow-md"
              >
                {projectSessionId && nativeWorkingRevision === null
                  ? 'Waiting for native Project admission before preparing Play…'
                  : 'Preparing the runtime Project for Play…'}
              </div>
            </div>
          ) : null}
          {!showPlayStartupWaiting && !showPlayStartupFailure ? (
            <PlayDeferredVideoWaitOverlay
              snapshotStore={snapshotStore}
              projectSessionId={projectSessionId}
              project={project}
              previewControls={previewControls}
              videoReadiness={playVideoReadiness}
              onResetPlay={() => {
                if (previewControls) {
                  handleRuntimeCommand(
                    () => previewControls.controller.runtimeReset(),
                    'Runtime reset',
                  );
                }
              }}
            />
          ) : null}
          {showPlayStartupFailure ? (
            <div className="pointer-events-none absolute inset-x-4 top-14 bottom-4 z-10 flex items-center justify-center">
              <div
                role="alert"
                aria-label="Play startup failed"
                className="pointer-events-auto max-h-full w-full max-w-lg overflow-y-auto rounded-md border border-destructive/50 bg-background/95 p-4 text-center text-sm shadow-md"
              >
                <p className="font-medium text-destructive">
                  Play could not load the runtime Project.
                </p>
                <p className="mt-1 break-words text-xs">{playStartupFailureMessage}</p>
                <Button
                  className="mt-3"
                  size="sm"
                  variant="outline"
                  onClick={() => {
                    setRuntimeLoadError(null);
                    if (
                      compiledProjectState.loadedSourceFingerprint !== null &&
                      canReloadLatestProject
                    )
                      reloadLatestCompiledProject();
                    else setPreparationAttempt((value) => value + 1);
                  }}
                >
                  Retry Play preparation
                </Button>
              </div>
            </div>
          ) : null}
        </div>
      </ResizePanel>
      <PanelResizeSeparator orientation="horizontal" aria-label="Resize Play Inspector" />
      <ResizePanel
        id="full-game-preview-inspector"
        defaultSize="300px"
        minSize="260px"
        maxSize="55%"
      >
        <RuntimeInspector
          devtoolsSnapshot={devtoolsSnapshot}
          debuggerSupported={previewCapabilities.includes('rmlui-debugger-v1')}
          debugReportSupported={previewCapabilities.includes('devtools-debug-report-v1')}
          snapshotStore={snapshotStore}
          project={project}
          controlsContext={previewControls}
          compiledProjectState={compiledProjectState}
          canReloadLatestProject={canReloadLatestProject}
          runtimeBlockers={exportedCompiledProject.blockers}
          mode={mode}
          recorderDraft={recorderDraft}
          targetTestId={targetTestId}
          onTargetTestIdChange={setTargetTestId}
          onModeChange={setMode}
          onCommand={handleRuntimeCommand}
          onReloadLatestProject={() => reloadLatestCompiledProject()}
          onRecorderStart={startRecording}
          onRecorderStop={stopRecording}
          onRecorderClear={clearRecording}
          onRecorderUndoLast={undoLastRecordedAction}
          onRecorderReplay={replayRecording}
          onRecorderSaveNew={saveRecordingAsNewTest}
          onRecorderApplyExisting={applyRecordingToExistingTest}
          onOpenSavedTest={openSavedTest}
        />
      </ResizePanel>
    </Group>
  );
}
