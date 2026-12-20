import { SessionStagesEditor } from './SessionStagesEditor';
import {
  PlayerProfileSettingsEditor,
  InputActionSettingsEditor,
  DialogueMetadataSettingsEditor,
} from './PlayerLoopSettingsEditors';
import { listComfyUiWorkflowLibrary } from '@/comfyui/comfyui-service';
import { PackagedReactInputBaseline } from '@/benchmarks/PackagedReactInputBaseline';
import { projectEdits } from '@/commands/project-editing';
import {
  ProjectFieldError,
  ProjectFieldInput,
  ProjectFieldNumber,
  ProjectFieldSwitch,
  useProjectField,
} from '@/commands/use-project-field';
import {
  CategorizedEditorLayout,
  type CategorizedEditorCategory,
} from '@/components/CategorizedEditorLayout';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from '@/components/ui/card';
import { ColorField } from '@/components/ui/color-field';
import {
  Dialog,
  DialogDescription,
  DialogFooter,
  DialogPopup,
  DialogTitle,
} from '@/components/ui/dialog';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { Switch } from '@/components/ui/switch';
import { DiagnosticList } from '@/diagnostics/DiagnosticList';
import { resolveProjectDiagnosticTarget } from '@/diagnostics/diagnostic-navigation';
import { useNativeProjectDiagnostics } from '@/project/native-project-diagnostics';
import { useConfigurationAutosaveStatus } from '@/project/project-configuration-autosave';
import { projectForEditor } from '@/project/project-for-editor';
import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { useProjectStore } from '@/project/project-store';
import { PROJECT_SETTINGS_SAVE_UNIT_ID } from '@/project/save-unit-registry';
import { usePreferencesStore } from '@/stores/preferences-store';
import {
  buildComfyUiWorkflowsTab,
  buildLocalizationTab,
  buildTypographyTab,
  type WorkbenchEditorProps,
} from '@/workbench/editor-registry';
import {
  withPendingInputCommit,
  collectPendingInputDiagnostics,
  usePendingInputStore,
} from '@/workbench/pending-input-store';
import {
  navigateToWorkbenchTarget,
  registerWorkbenchTargetHandler,
} from '@/workbench/workbench-navigation';
import {
  captureScrollViewState,
  captureSourceEditorViewStates,
  isScrollViewState,
  parseSourceEditorViewStates,
  restoreScrollViewState,
  restoreSourceEditorViewStates,
  useSourceEditorViewStateRefs,
  useWorkbenchEditorTabState,
  useWorkbenchTabStateStore,
  type ScrollViewState,
  type SourceEditorViewStates,
  type WorkbenchTabStatePayload,
} from '@/workbench/workbench-tab-state';
import { SearchSelectorDialog } from '@/workspace/SearchSelectorDialog';
import { buildCommandPaletteItems, filterSelectorItems } from '@/workspace/command-palette-search';
import {
  AppWindow,
  BadgeInfo,
  Blocks,
  Gauge,
  Image,
  LayoutTemplate,
  MonitorCog,
  MousePointer2,
  Plus,
  ShieldCheck,
  Sparkles,
  Trash2,
  Volume2,
} from 'lucide-react';
import { useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import type { RoomNavigationTransition } from '../../../shared/project-schema/authoring-rooms';
import {
  changeRoomNavigationKind,
  RoomNavigationPolicyFields,
} from '../rooms/RoomNavigationPolicyFields';
import { parseAssetData } from '../../../shared/project-schema/authoring-assets';
import {
  audioPurposeValues,
  type AudioPurpose,
  type ProjectAudioSettings,
} from '../../../shared/project-schema/authoring-audio';
import {
  DEFAULT_VIDEO_MAX_RESOLUTION,
  DEFAULT_VIDEO_QUALITY,
  VIDEO_MAX_RESOLUTION_DIMENSION,
  VIDEO_MAX_RESOLUTION_PRESET_BOUNDS,
  videoMaxResolutionPresetValues,
  videoQualityValues,
  type ProjectVideoSettings,
  type VideoMaxResolution,
  type VideoQuality,
} from '../../../shared/project-schema/authoring-video';
import {
  defaultInteractableInstanceData,
  parseInteractableData,
  type InteractableInstanceData,
} from '../../../shared/project-schema/authoring-interactables';
import {
  defaultInteractionProgram,
  type InteractionProgram,
} from '../../../shared/project-schema/authoring-interaction-programs';
import {
  PROJECT_INVENTORY_ID,
  PROJECT_INVENTORY_LABEL,
  projectInventoryRef,
} from '../../../shared/project-schema/authoring-inventories';
import {
  getSystemLayoutSetting,
  isSystemLayoutCompatible,
  systemLayoutRoleValues,
  type SystemLayoutRole,
} from '../../../shared/project-schema/authoring-layouts';
import { type AuthoringProject } from '../../../shared/project-schema/authoring-project';
import {
  deriveProjectDisplayGeometry,
  projectSettingsForEditing,
  systemCursorNames,
  type ProjectAccessibilityScalePolicy,
  type ProjectAppSettings,
  type ProjectCursorSettings,
  type ProjectDisplaySettings,
  type SystemCursorName,
} from '../../../shared/project-schema/authoring-project-settings';
import {
  assetMemoryBuiltinPresetValues,
  resolveAssetMemoryPolicy,
  type AssetMemoryBuiltinPreset,
  type AssetMemoryPolicyDefinition,
} from '../../../shared/project-schema/platform-export-contracts';
import { MAX_REFERENCE_RESOLUTION_DIMENSION } from '../../../shared/project-schema/project-display-contract';
import { AssetPreview } from '../assets/AssetPreview';
import { InteractionProgramEditor } from '../interactions/InteractionProgramEditor';

const PROJECT_SETTINGS_EDITOR_TAB_STATE_SCHEMA = 'noveltea.editor.tab-state.project-settings';

const AUDIO_PURPOSE_LABELS: Record<AudioPurpose, string> = {
  music: 'Music',
  ambience: 'Ambience',
  voice: 'Voice',
  'sound-effect': 'Sound Effects',
  'ui-sound': 'UI Sound',
};

type ProjectSettingsCategory =
  | 'general'
  | 'runtime'
  | 'rollback'
  | 'profiles'
  | 'input-actions'
  | 'asset-memory'
  | 'display'
  | 'audio'
  | 'cursors'
  | 'title-screen'
  | 'app-identity'
  | 'distribution-notices'
  | 'integrations'
  | 'transitions'
  | 'status';

const projectSettingsCategories: readonly CategorizedEditorCategory<ProjectSettingsCategory>[] = [
  {
    id: 'general',
    label: 'General',
    description: 'Project metadata, entrypoint, and startup behavior.',
    icon: AppWindow,
  },
  {
    id: 'runtime',
    label: 'Runtime',
    description: 'Built-in layouts and default runtime resources.',
    icon: LayoutTemplate,
  },
  {
    id: 'profiles',
    label: 'projectSettings.profiles.categoryLabel',
    description: 'projectSettings.profiles.categoryDescription',
    icon: BadgeInfo,
  },
  {
    id: 'input-actions',
    label: 'projectSettings.inputActions.categoryLabel',
    description: 'projectSettings.inputActions.categoryDescription',
    icon: MousePointer2,
  },
  {
    id: 'rollback',
    label: 'projectSettings.rollback.categoryLabel',
    description: 'projectSettings.rollback.categoryDescription',
    icon: Gauge,
  },
  {
    id: 'asset-memory',
    label: 'Asset Memory',
    description: 'Reusable target-relative asset residency policies.',
    icon: Gauge,
  },
  {
    id: 'display',
    label: 'Display',
    description: 'Canvas, raster, presentation, and accessibility scaling.',
    icon: MonitorCog,
  },
  {
    id: 'audio',
    label: 'Audio',
    description: 'Purpose mixing, mute defaults, and Voice ducking.',
    icon: Volume2,
  },
  {
    id: 'cursors',
    label: 'projectSettings.cursors.categoryLabel',
    description: 'projectSettings.cursors.categoryDescription',
    icon: MousePointer2,
  },
  {
    id: 'title-screen',
    label: 'Title Screen',
    description: 'Content shown by the built-in title and menu layout.',
    icon: Image,
  },
  {
    id: 'app-identity',
    label: 'App Identity',
    description: 'Package identity, localization, branding, and platform overrides.',
    icon: BadgeInfo,
  },
  {
    id: 'distribution-notices',
    label: 'Distribution Notices',
    description: 'Plain-text notices included with every Runtime Package.',
    icon: ShieldCheck,
  },
  {
    id: 'integrations',
    label: 'Integrations',
    description: 'Project-visible editor integrations and workflow summaries.',
    icon: Blocks,
  },
  {
    id: 'transitions',
    label: 'Transitions',
    description: 'Project-wide navigation presentation defaults.',
    icon: Sparkles,
  },
  {
    id: 'status',
    label: 'Status',
    description: 'Export readiness and project-settings diagnostics.',
    icon: ShieldCheck,
  },
];

function isProjectSettingsCategory(value: unknown): value is ProjectSettingsCategory {
  return projectSettingsCategories.some((category) => category.id === value);
}

function projectSettingsCategoryForTarget(targetId: string): ProjectSettingsCategory {
  if (
    [
      'projectSettings.profiles',
      'projectSettings.unlocks',
      'projectSettings.profileProperties',
    ].some((prefix) => targetId.startsWith(prefix))
  )
    return 'profiles';
  if (targetId.startsWith('projectSettings.inputActions')) return 'input-actions';
  if (targetId.startsWith('projectSettings.rollback')) return 'rollback';
  if (
    targetId.startsWith('projectSettings.distributionNotices') ||
    targetId.startsWith('projectSettings.field.distributionNotice')
  )
    return 'distribution-notices';
  if (
    targetId.startsWith('projectSettings.metadata') ||
    targetId.startsWith('projectSettings.startup') ||
    targetId === PROJECT_SETTINGS_FIELD_ANCHORS['/entrypoint'] ||
    targetId === PROJECT_SETTINGS_FIELD_ANCHORS['/bootstrapModule'] ||
    targetId === PROJECT_SETTINGS_FIELD_ANCHORS['/project/name'] ||
    targetId === PROJECT_SETTINGS_FIELD_ANCHORS['/project/version']
  )
    return 'general';
  if (
    targetId.startsWith('projectSettings.runtime') ||
    targetId.startsWith('projectSettings.dialogueLineMetaShape') ||
    targetId.startsWith('projectSettings.sessionStages') ||
    targetId.startsWith('projectSettings.field.systemLayout') ||
    targetId === PROJECT_SETTINGS_FIELD_ANCHORS['/typography/defaultFontFamily']
  )
    return 'runtime';
  if (targetId.startsWith('projectSettings.assetMemory')) return 'asset-memory';
  if (
    targetId.startsWith('projectSettings.display') ||
    targetId.startsWith('projectSettings.field.referenceResolution') ||
    targetId.startsWith('projectSettings.field.worldRasterPolicy') ||
    targetId.startsWith('projectSettings.field.displayBarColor') ||
    targetId.startsWith('projectSettings.field.uiScale') ||
    targetId.startsWith('projectSettings.field.textScale')
  )
    return 'display';
  if (
    targetId.startsWith('projectSettings.audio') ||
    targetId.startsWith('projectSettings.field.audio')
  )
    return 'audio';
  if (
    targetId.startsWith('projectSettings.cursors') ||
    targetId.startsWith('projectSettings.field.cursor')
  )
    return 'cursors';
  if (
    targetId.startsWith('projectSettings.titleScreen') ||
    targetId.startsWith('projectSettings.field.titleImage') ||
    targetId.startsWith('projectSettings.field.startLabel')
  )
    return 'title-screen';
  if (
    targetId.startsWith('projectSettings.packageIdentity') ||
    (targetId.startsWith('projectSettings.field.') &&
      !targetId.startsWith('projectSettings.field.transition'))
  )
    return 'app-identity';
  if (targetId.startsWith('projectSettings.comfyuiWorkflows')) return 'integrations';
  if (
    targetId.startsWith('projectSettings.roomNavigationTransition') ||
    targetId.startsWith('projectSettings.field.transition')
  )
    return 'transitions';
  return 'status';
}

const PROJECT_SETTINGS_FIELD_ANCHORS: Record<string, string> = {
  '/settings/rollback/maxSteps': 'projectSettings.rollback.maxSteps',
  '/settings/rollback/memoryBudgetBytes': 'projectSettings.rollback.memoryBudgetBytes',
  '/entrypoint': 'projectSettings.field.entrypoint',
  '/bootstrapModule': 'projectSettings.field.bootstrapModule',
  '/project/name': 'projectSettings.field.projectName',
  '/project/version': 'projectSettings.field.projectVersion',
  '/typography/defaultFontFamily': 'projectSettings.field.defaultFont',
  '/settings/display/referenceResolution/width': 'projectSettings.field.referenceResolutionWidth',
  '/settings/display/referenceResolution/height': 'projectSettings.field.referenceResolutionHeight',
  '/settings/display/worldRasterPolicy': 'projectSettings.field.worldRasterPolicy',
  '/settings/display/barColor': 'projectSettings.field.displayBarColor',
  '/settings/accessibility/uiScale/enabled': 'projectSettings.field.uiScaleEnabled',
  '/settings/accessibility/uiScale/minimum': 'projectSettings.field.uiScaleMinimum',
  '/settings/accessibility/uiScale/maximum': 'projectSettings.field.uiScaleMaximum',
  '/settings/accessibility/textScale/enabled': 'projectSettings.field.textScaleEnabled',
  '/settings/accessibility/textScale/minimum': 'projectSettings.field.textScaleMinimum',
  '/settings/accessibility/textScale/maximum': 'projectSettings.field.textScaleMaximum',
  '/settings/audio/purposes/music/volume': 'projectSettings.field.audioMusicVolume',
  '/settings/audio/purposes/music/muted': 'projectSettings.field.audioMusicMuted',
  '/settings/audio/purposes/ambience/volume': 'projectSettings.field.audioAmbienceVolume',
  '/settings/audio/purposes/ambience/muted': 'projectSettings.field.audioAmbienceMuted',
  '/settings/audio/purposes/voice/volume': 'projectSettings.field.audioVoiceVolume',
  '/settings/audio/purposes/voice/muted': 'projectSettings.field.audioVoiceMuted',
  '/settings/audio/purposes/sound-effect/volume': 'projectSettings.field.audioSoundEffectVolume',
  '/settings/audio/purposes/sound-effect/muted': 'projectSettings.field.audioSoundEffectMuted',
  '/settings/audio/purposes/ui-sound/volume': 'projectSettings.field.audioUiSoundVolume',
  '/settings/audio/purposes/ui-sound/muted': 'projectSettings.field.audioUiSoundMuted',
  '/settings/audio/voiceDucking/enabled': 'projectSettings.field.audioVoiceDuckingEnabled',
  '/settings/audio/voiceDucking/musicGain': 'projectSettings.field.audioVoiceDuckingMusicGain',
  '/settings/audio/voiceDucking/ambienceGain':
    'projectSettings.field.audioVoiceDuckingAmbienceGain',
  '/settings/audio/voiceDucking/attackMs': 'projectSettings.field.audioVoiceDuckingAttackMs',
  '/settings/audio/voiceDucking/releaseMs': 'projectSettings.field.audioVoiceDuckingReleaseMs',
  '/settings/audio/voiceDucking/holdMs': 'projectSettings.field.audioVoiceDuckingHoldMs',
  '/settings/cursors': 'projectSettings.field.cursors',
  '/settings/titleScreen/titleImage': 'projectSettings.field.titleImage',
  '/settings/titleScreen/startLabel': 'projectSettings.field.startLabel',
  '/settings/app/displayName': 'projectSettings.field.appDisplayName',
  '/settings/distributionNotices': 'projectSettings.distributionNotices',
  '/settings/app/shortName': 'projectSettings.field.appShortName',
  '/settings/app/publisher': 'projectSettings.field.publisher',
  '/settings/app/applicationId': 'projectSettings.field.applicationId',
  '/settings/app/saveNamespace': 'projectSettings.field.saveNamespace',
  '/settings/app/versionName': 'projectSettings.field.versionName',
  '/settings/app/buildNumber': 'projectSettings.field.buildNumber',
  '/settings/app/defaultLocale': 'projectSettings.field.defaultLocale',
  '/settings/app/icon': 'projectSettings.field.projectIcon',
  '/settings/app/launchImage': 'projectSettings.field.launchImage',
  '/settings/app/themeColor': 'projectSettings.field.themeColor',
  '/settings/app/accentColor': 'projectSettings.field.accentColor',
  '/settings/app/launchBackgroundColor': 'projectSettings.field.launchBackgroundColor',
  '/settings/app/android/applicationId': 'projectSettings.field.androidApplicationId',
  '/settings/app/desktop/appleBundleId': 'projectSettings.field.appleBundleId',
  '/settings/app/desktop/linuxDesktopId': 'projectSettings.field.linuxDesktopId',
  '/settings/app/desktop/windowsIdentity': 'projectSettings.field.windowsIdentity',
  '/settings/presentation/roomNavigationTransition/kind': 'projectSettings.field.transitionKind',
  '/settings/presentation/roomNavigationTransition/durationMs':
    'projectSettings.field.transitionDuration',
  '/settings/presentation/roomNavigationTransition/color': 'projectSettings.field.transitionColor',
};

function pathsOverlap(left: string, right: string) {
  return left === right || left.startsWith(`${right}/`) || right.startsWith(`${left}/`);
}

async function commandSucceeded(resultPromise: ReturnType<typeof runProjectCommand>) {
  const result = await resultPromise;
  return result.ok && !result.diagnostics.some((diagnostic) => diagnostic.severity === 'error');
}

function cursorTargetSelection(target: ProjectCursorSettings['defaults']['hotspot']) {
  if (target.kind === 'system') return `system:${target.cursor}`;
  if (target.kind === 'named') return `named:${target.id}`;
  if (target.kind === 'inherit') return 'inherit:pointer';
  return 'none';
}

function cursorTargetFromSelection(value: string): ProjectCursorSettings['defaults']['hotspot'] {
  if (value === 'none') return { kind: 'none' };
  if (value === 'inherit:pointer') return { kind: 'inherit', semantic: 'pointer' };
  if (value.startsWith('named:')) return { kind: 'named', id: value.slice('named:'.length) };
  return {
    kind: 'system',
    cursor: value.slice('system:'.length) as SystemCursorName,
  };
}

function CursorTestPad({
  assetId,
  hotspotX,
  hotspotY,
}: {
  assetId: string;
  hotspotX: number;
  hotspotY: number;
}) {
  const { t } = useTranslation('workspace');
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const [url, setUrl] = useState<string | null>(null);
  useEffect(() => {
    let canceled = false;
    setUrl(null);
    if (!projectSessionId) return;
    void window.noveltea
      .resolveProjectOriginalAssetUrl(projectSessionId, assetId)
      .then((result) => {
        if (!canceled) setUrl(result.ok ? result.url : null);
      });
    return () => {
      canceled = true;
    };
  }, [assetId, projectSessionId]);
  return (
    <div
      className="flex h-16 items-center justify-center rounded border border-dashed text-xs text-muted-foreground"
      style={url ? { cursor: `url("${url}") ${hotspotX} ${hotspotY}, default` } : undefined}
    >
      {url
        ? t('projectSettings.cursors.testPadReady')
        : t('projectSettings.cursors.testPadUnavailable')}
    </div>
  );
}

interface PendingNumberInputProps {
  id: string;
  path: string;
  value: number | undefined;
  optional?: boolean;
  invalid: boolean;
  onCommit: (value: number | undefined) => boolean | Promise<boolean>;
  onBlur?: () => void;
}

/** A numeric input may commit the exact raw value it just staged. Keep all
 * other incomplete input protected while the native command is queued. */
async function commitPendingNumericInput(
  path: string,
  raw: string,
  onCommit: () => boolean | Promise<boolean>,
): Promise<boolean> {
  const committed = await withPendingInputCommit(
    PROJECT_SETTINGS_SAVE_UNIT_ID,
    path,
    raw,
    onCommit,
  );
  if (committed) {
    const store = usePendingInputStore.getState();
    if (store.entriesBySaveUnitId[PROJECT_SETTINGS_SAVE_UNIT_ID]?.[path]?.value === raw)
      store.clearPendingInput(PROJECT_SETTINGS_SAVE_UNIT_ID, path);
  }
  return committed;
}

function PendingNumberInput({
  id,
  path,
  value,
  optional = false,
  invalid,
  onCommit,
  onBlur,
}: PendingNumberInputProps) {
  const pending = usePendingInputStore(
    (state) => state.entriesBySaveUnitId[PROJECT_SETTINGS_SAVE_UNIT_ID]?.[path],
  );
  const setPendingInput = usePendingInputStore((state) => state.setPendingInput);
  const rawValue = pending?.value ?? (value === undefined ? '' : String(value));

  return (
    <Input
      id={id}
      inputMode="numeric"
      value={rawValue}
      aria-invalid={invalid || Boolean(pending)}
      data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS[path]}
      onBlur={onBlur}
      onChange={async (event) => {
        const raw = event.currentTarget.value;
        setPendingInput(PROJECT_SETTINGS_SAVE_UNIT_ID, path, {
          value: raw,
          diagnosticCode: 'editor.pending-input.number.invalid',
        });
        if (optional && raw === '') {
          await commitPendingNumericInput(path, raw, () => onCommit(undefined));
          return;
        }
        if (/^[+-]?\d+$/.test(raw)) {
          const parsed = Number(raw);
          if (Number.isSafeInteger(parsed))
            await commitPendingNumericInput(path, raw, () => onCommit(parsed));
        }
      }}
    />
  );
}

interface PendingDecimalInputProps {
  id: string;
  path: string;
  value: number;
  invalid: boolean;
  onCommit: (value: number) => boolean | Promise<boolean>;
}

function PendingDecimalInput({ id, path, value, invalid, onCommit }: PendingDecimalInputProps) {
  const pending = usePendingInputStore(
    (state) => state.entriesBySaveUnitId[PROJECT_SETTINGS_SAVE_UNIT_ID]?.[path],
  );
  const setPendingInput = usePendingInputStore((state) => state.setPendingInput);
  const rawValue = pending?.value ?? String(value);

  return (
    <Input
      id={id}
      inputMode="decimal"
      value={rawValue}
      aria-invalid={invalid || Boolean(pending)}
      data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS[path]}
      onChange={async (event) => {
        const raw = event.currentTarget.value;
        setPendingInput(PROJECT_SETTINGS_SAVE_UNIT_ID, path, {
          value: raw,
          diagnosticCode: 'editor.pending-input.number.invalid',
        });
        if (/^[+-]?(?:\d+|\d+\.\d+|\.\d+)$/.test(raw)) {
          const parsed = Number(raw);
          if (Number.isFinite(parsed))
            await commitPendingNumericInput(path, raw, () => onCommit(parsed));
        }
      }}
    />
  );
}

function RollbackPolicyEditor({
  project,
  tabId,
  fieldInvalid,
}: {
  project: AuthoringProject;
  tabId: string;
  fieldInvalid: (path: string) => boolean;
}) {
  const { t } = useTranslation('workspace');
  const field = useProjectField({
    tabId,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/settings/rollback',
    label: t('projectSettings.rollback.updateCommand'),
    value: toJsonValue(project.settings.rollback ?? {}),
  });
  const policy = field.value as NonNullable<AuthoringProject['settings']['rollback']>;
  const update = (patch: Partial<typeof policy>) => {
    const next = { ...policy, ...patch };
    field.change(JSON.parse(JSON.stringify(next)));
    return field.flush();
  };
  const switches = [
    ['enabled', t('projectSettings.rollback.enabled')],
    ['allowAcrossChoices', t('projectSettings.rollback.allowAcrossChoices')],
    ['allowAcrossRoomTransitions', t('projectSettings.rollback.allowAcrossRoomTransitions')],
    ['allowAcrossStageActivities', t('projectSettings.rollback.allowAcrossStageActivities')],
  ] as const;
  return (
    <Card data-workbench-anchor="projectSettings.rollback">
      <CardHeader>
        <CardTitle>{t('projectSettings.rollback.title')}</CardTitle>
        <CardDescription>{t('projectSettings.rollback.description')}</CardDescription>
      </CardHeader>
      <CardContent className="space-y-3">
        {switches.map(([key, label]) => (
          <label
            key={key}
            className="flex items-center gap-2"
            data-workbench-anchor={`projectSettings.rollback.${key}`}
          >
            <Switch
              checked={policy[key] ?? true}
              aria-invalid={fieldInvalid(`/settings/rollback/${key}`)}
              onCheckedChange={(checked) => {
                void update({ [key]: checked });
                field.endSession();
              }}
            />
            {label}
          </label>
        ))}
        <div className="grid gap-2 @3xl:grid-cols-2">
          <div className="space-y-1">
            <Label htmlFor="rollback-max-steps">
              {t('projectSettings.rollback.maxStepsLabel')}
            </Label>
            <PendingNumberInput
              id="rollback-max-steps"
              path="/settings/rollback/maxSteps"
              value={policy.maxSteps}
              optional
              invalid={fieldInvalid('/settings/rollback/maxSteps')}
              onCommit={(maxSteps) => update({ maxSteps })}
              onBlur={field.endSession}
            />
          </div>
          <div className="space-y-1">
            <Label htmlFor="rollback-memory-budget">
              {t('projectSettings.rollback.memoryBudgetLabel')}
            </Label>
            <PendingNumberInput
              id="rollback-memory-budget"
              path="/settings/rollback/memoryBudgetBytes"
              value={policy.memoryBudgetBytes}
              optional
              invalid={fieldInvalid('/settings/rollback/memoryBudgetBytes')}
              onCommit={(memoryBudgetBytes) => update({ memoryBudgetBytes })}
              onBlur={field.endSession}
            />
          </div>
        </div>
        <ProjectFieldError field={field} />
      </CardContent>
    </Card>
  );
}

function ProjectTransitionColorField({ tabId, value }: { tabId: string; value: string | null }) {
  const draft = useProjectField({
    tabId,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/settings/presentation/roomNavigationTransition/color',
    value,
    label: 'Update room navigation fade color',
  });
  return (
    <>
      <ColorField ariaLabel="Fade color" value={draft.value} onValueChange={draft.change} />
      <ProjectFieldError field={draft} />
    </>
  );
}

interface ProjectSettingsEditorTabStatePayload {
  activeCategory: ProjectSettingsCategory;
  scroll?: ScrollViewState;
  sourceViewStates?: SourceEditorViewStates;
}

type ProjectSettingsEditorTabState = WorkbenchTabStatePayload & {
  schema: typeof PROJECT_SETTINGS_EDITOR_TAB_STATE_SCHEMA;
  payload?: ProjectSettingsEditorTabStatePayload;
};

function parseProjectSettingsEditorTabState(
  value: WorkbenchTabStatePayload,
): ProjectSettingsEditorTabStatePayload | null {
  if (
    value.schema !== PROJECT_SETTINGS_EDITOR_TAB_STATE_SCHEMA ||
    typeof value.payload !== 'object' ||
    value.payload === null ||
    Array.isArray(value.payload)
  )
    return null;
  const payload = value.payload as Record<string, unknown>;
  if (!isProjectSettingsCategory(payload.activeCategory)) return null;
  return {
    activeCategory: payload.activeCategory,
    scroll: isScrollViewState(payload.scroll) ? payload.scroll : undefined,
    sourceViewStates: parseSourceEditorViewStates(payload.sourceViewStates),
  };
}

function systemLayoutSelectedId(role: SystemLayoutRole, layoutId: string | null | undefined) {
  return layoutId ? `record:layouts:${layoutId}` : `system-layout-built-in:${role}`;
}

function nullableValue(value: string) {
  return value === '__built_in__' || value === '__none__' ? null : value;
}

function nextInventoryInstanceId(project: AuthoringProject, definitionId: string) {
  if (!project.interactableInstances[definitionId]) return definitionId;
  let suffix = 2;
  while (project.interactableInstances[`${definitionId}-${suffix}`]) suffix += 1;
  return `${definitionId}-${suffix}`;
}

function runProjectCommand(type: string, payload: unknown, label: string) {
  return projectEdits.execute({
    type,
    label,
    payload,
    originSaveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    persistencePolicy: 'manual-save',
  });
}

function ProjectInventoryInstanceRow({
  instance,
  tabId,
  label,
  stackable,
  stackLimit,
}: {
  instance: InteractableInstanceData;
  tabId: string;
  label: string;
  stackable: boolean;
  stackLimit: number | null;
}) {
  const location = useProjectField({
    tabId,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: buildJsonPointer(['interactableInstances', instance.id, 'location']),
    label: `Remove ${label} from Inventory`,
    value: toJsonValue(instance.location),
    scope: 'exact-instance',
  });
  // Retain the mounted field controller while a removal is pending so its
  // recoverable native intent survives the optimistic row disappearance.
  // A failed native removal must remain visible for Use Current / Keep Mine.
  const removed = (location.value as InteractableInstanceData['location']).kind !== 'inventory';
  if (removed && location.status !== 'error' && location.status !== 'conflict') return null;
  return (
    <div className="grid gap-2 rounded border p-2 @3xl:grid-cols-[minmax(0,1fr)_7rem_auto] @3xl:items-center">
      <div className="min-w-0">
        <div className="truncate text-sm font-medium">{label}</div>
        <div className="truncate text-xs text-muted-foreground">{instance.id}</div>
      </div>
      {stackable ? (
        <Label className="gap-1">
          Quantity
          <ProjectFieldNumber
            aria-label={`Quantity for ${instance.id}`}
            tabId={tabId}
            saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
            path={buildJsonPointer(['interactableInstances', instance.id, 'quantity'])}
            scope="exact-instance"
            label={`Update ${label} quantity`}
            value={instance.quantity}
            min={1}
            max={stackLimit ?? undefined}
          />
        </Label>
      ) : (
        <span className="text-xs text-muted-foreground">Quantity 1</span>
      )}
      <Button
        type="button"
        size="sm"
        variant="outline"
        onClick={() => {
          // Quantity is a dependent edit: enqueue its latest native value
          // before removing this item from the Settings-owned Inventory.
          if (stackable)
            void projectEdits.flushField(
              buildJsonPointer(['interactableInstances', instance.id, 'quantity']),
            );
          location.change({ kind: 'unplaced' });
          location.endSession();
          void location.flush();
        }}
      >
        Remove
      </Button>
      <ProjectFieldError field={location} />
    </div>
  );
}

function ProjectInventoryContentsEditor({
  project,
  tabId,
}: {
  project: AuthoringProject;
  tabId: string;
}) {
  const definitions = Object.values(project.interactables)
    .map((record) => ({ record, data: parseInteractableData(record.data) }))
    .filter(
      (
        entry,
      ): entry is { record: (typeof entry)['record']; data: NonNullable<typeof entry.data> } =>
        Boolean(entry.data),
    )
    .sort((left, right) => left.record.label.localeCompare(right.record.label));
  const [definitionId, setDefinitionId] = useState(definitions[0]?.record.id ?? '');
  const selected = definitions.find((entry) => entry.record.id === definitionId) ?? definitions[0];
  const [quantityText, setQuantityText] = useState('1');
  const contents = Object.values(project.interactableInstances)
    .filter(
      (instance) =>
        instance.location.kind === 'inventory' &&
        instance.location.inventory.owner.kind === 'project' &&
        instance.location.inventory.inventoryId === PROJECT_INVENTORY_ID,
    )
    .sort((left, right) => left.id.localeCompare(right.id));

  useEffect(() => {
    if (!selected && definitions[0]) setDefinitionId(definitions[0].record.id);
  }, [definitions, selected]);

  const parsedQuantity = Number(quantityText);
  const quantity =
    selected?.data.stackable && Number.isSafeInteger(parsedQuantity) && parsedQuantity > 0
      ? Math.min(parsedQuantity, selected.data.stackLimit ?? Number.MAX_SAFE_INTEGER)
      : 1;

  function addStartingItem() {
    if (!selected) return;
    const instanceId = nextInventoryInstanceId(project, selected.record.id);
    const instance = defaultInteractableInstanceData(selected.record.id, selected.record.id, {
      kind: 'inventory',
      inventory: projectInventoryRef(),
    });
    instance.id = instanceId;
    instance.quantity = quantity;
    void runProjectCommand(
      'project.addAtPath',
      { path: `/interactableInstances/${instanceId}`, value: instance },
      `Add ${selected.record.label} to Inventory`,
    );
  }

  return (
    <div className="space-y-2 @3xl:col-span-2">
      <div>
        <Label>{PROJECT_INVENTORY_LABEL}</Label>
        <p className="mt-1 text-xs text-muted-foreground">
          Starting contents of the project&apos;s default player Inventory.
        </p>
      </div>
      {contents.length > 0 ? (
        <div className="space-y-2">
          {contents.map((instance) => {
            const definition = project.interactables[instance.definition.$ref.id];
            const data = definition ? parseInteractableData(definition.data) : null;
            return (
              <ProjectInventoryInstanceRow
                key={instance.id}
                instance={instance}
                tabId={tabId}
                label={definition?.label ?? instance.definition.$ref.id}
                stackable={Boolean(data?.stackable)}
                stackLimit={data?.stackLimit ?? null}
              />
            );
          })}
        </div>
      ) : (
        <p className="text-xs text-muted-foreground">Inventory starts empty.</p>
      )}
      <div className="grid gap-2 @3xl:grid-cols-[minmax(0,1fr)_7rem_auto] @3xl:items-end">
        <Label className="gap-1">
          Interactable
          <select
            aria-label="Inventory Interactable"
            className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
            value={selected?.record.id ?? ''}
            disabled={definitions.length === 0}
            onChange={(event) => setDefinitionId(event.currentTarget.value)}
          >
            {definitions.length === 0 ? <option value="">No Interactables</option> : null}
            {definitions.map(({ record }) => (
              <option key={record.id} value={record.id}>
                {record.label} ({record.id})
              </option>
            ))}
          </select>
        </Label>
        {selected?.data.stackable ? (
          <Label className="gap-1">
            Quantity
            <Input
              aria-label="New inventory quantity"
              type="number"
              min={1}
              max={selected.data.stackLimit ?? undefined}
              value={quantityText}
              onChange={(event) => setQuantityText(event.currentTarget.value)}
            />
          </Label>
        ) : (
          <div className="text-xs text-muted-foreground">Quantity 1</div>
        )}
        <Button type="button" size="sm" disabled={!selected} onClick={addStartingItem}>
          Add
        </Button>
      </div>
    </div>
  );
}

const ASSET_MEMORY_MIB = 1024 * 1024;

function formatAssetMemoryMiB(bytes: number) {
  return `${Math.round((bytes / ASSET_MEMORY_MIB) * 10) / 10} MiB`;
}

function uniqueAssetMemoryPolicyId(
  policies: readonly AssetMemoryPolicyDefinition[],
  base = 'memory-policy',
) {
  const ids = new Set(policies.map((policy) => policy.id));
  if (!ids.has(base)) return base;
  let index = 2;
  while (ids.has(`${base}-${index}`)) index += 1;
  return `${base}-${index}`;
}

function uniqueAssetMemoryPolicyLabel(
  policies: readonly AssetMemoryPolicyDefinition[],
  base: string,
) {
  const labels = new Set(policies.map((policy) => policy.label.trim().toLowerCase()));
  if (!labels.has(base.toLowerCase())) return base;
  let index = 2;
  while (labels.has(`${base} (${index})`.toLowerCase())) index += 1;
  return `${base} (${index})`;
}

function AssetMemoryPoliciesEditor({
  project,
  tabId,
}: {
  project: AuthoringProject;
  tabId: string;
}) {
  const draft = useProjectField({
    tabId,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/export/assetMemoryPolicies',
    value: toJsonValue(project.export.assetMemoryPolicies),
    label: 'Update asset memory policies',
  });
  const policies = draft.value as AssetMemoryPolicyDefinition[];
  const [selectedPolicyId, setSelectedPolicyId] = useState(policies[0]?.id ?? '');
  const selectedPolicy = policies.find((policy) => policy.id === selectedPolicyId) ?? policies[0];

  useEffect(() => {
    if (!selectedPolicy && policies[0]) setSelectedPolicyId(policies[0].id);
    if (policies.length === 0 && selectedPolicyId) setSelectedPolicyId('');
  }, [policies, selectedPolicy, selectedPolicyId]);

  function replacePolicies(next: AssetMemoryPolicyDefinition[], _label: string) {
    draft.change(toJsonValue(next));
  }

  function updatePolicy(
    policyId: string,
    update: (policy: AssetMemoryPolicyDefinition) => AssetMemoryPolicyDefinition,
    label: string,
  ) {
    replacePolicies(
      policies.map((policy) => (policy.id === policyId ? update(policy) : policy)),
      label,
    );
  }

  function addPolicy() {
    const policy: AssetMemoryPolicyDefinition = {
      id: uniqueAssetMemoryPolicyId(policies),
      label: uniqueAssetMemoryPolicyLabel(policies, 'New Policy'),
      basePreset: 'balanced',
      overrides: {},
    };
    replacePolicies([...policies, policy], 'Add asset memory policy');
    setSelectedPolicyId(policy.id);
  }

  function duplicatePolicy() {
    if (!selectedPolicy) return;
    const policy: AssetMemoryPolicyDefinition = {
      ...structuredClone(selectedPolicy),
      id: uniqueAssetMemoryPolicyId(policies, selectedPolicy.id),
      label: uniqueAssetMemoryPolicyLabel(policies, selectedPolicy.label),
    };
    replacePolicies([...policies, policy], `Duplicate ${selectedPolicy.label}`);
    setSelectedPolicyId(policy.id);
  }

  const references = selectedPolicy
    ? project.export.profiles.filter(
        (profile) =>
          profile.assetMemory.kind === 'policy' &&
          profile.assetMemory.policyId === selectedPolicy.id,
      )
    : [];

  function deletePolicy() {
    if (!selectedPolicy || references.length > 0) return;
    const next = policies.filter((policy) => policy.id !== selectedPolicy.id);
    replacePolicies(next, `Delete ${selectedPolicy.label}`);
    setSelectedPolicyId(next[0]?.id ?? '');
  }

  function baseResolved(preset: AssetMemoryBuiltinPreset) {
    return resolveAssetMemoryPolicy('linux', { kind: 'builtin', preset });
  }

  function setByteOverride(
    field:
      | 'preparedCpuBytes'
      | 'gpuBytes'
      | 'audioBytes'
      | 'temporaryBytes'
      | 'warmPreparedCpuBytes'
      | 'warmGpuBytes'
      | 'warmAudioBytes',
    enabled: boolean,
  ) {
    if (!selectedPolicy) return;
    updatePolicy(
      selectedPolicy.id,
      (policy) => {
        const overrides = { ...policy.overrides };
        if (enabled) overrides[field] = baseResolved(policy.basePreset)[field];
        else delete overrides[field];
        return { ...policy, overrides };
      },
      `Update ${selectedPolicy.label} ${field}`,
    );
  }

  const resolutions = selectedPolicy
    ? [
        ['Desktop', 'linux'],
        ['Android', 'android'],
        ['Web', 'web'],
      ].map(([label, target]) => ({
        label,
        value: resolveAssetMemoryPolicy(
          target as 'linux' | 'android' | 'web',
          { kind: 'policy', policyId: selectedPolicy.id },
          policies,
        ),
      }))
    : [];

  const byteFields = [
    ['preparedCpuBytes', 'Prepared CPU'],
    ['gpuBytes', 'GPU'],
    ['audioBytes', 'Audio'],
    ['temporaryBytes', 'Temporary preparation'],
    ['warmPreparedCpuBytes', 'Warm prepared CPU'],
    ['warmGpuBytes', 'Warm GPU'],
    ['warmAudioBytes', 'Warm audio'],
  ] as const;

  return (
    <Card data-workbench-anchor="projectSettings.assetMemoryPolicies">
      <ProjectFieldError field={draft} />
      <CardHeader>
        <div className="flex items-start justify-between gap-3">
          <div>
            <CardTitle>Asset Memory Policies</CardTitle>
            <CardDescription>
              Define reusable policies based on Low, Balanced, or High. Total, temporary, and Warm
              fields inherit each target&apos;s built-in absolute values unless overridden.
            </CardDescription>
          </div>
          <Button type="button" size="sm" onClick={addPolicy}>
            Add Policy
          </Button>
        </div>
      </CardHeader>
      <CardContent className="space-y-4">
        {policies.length === 0 ? (
          <p className="text-sm text-muted-foreground">
            No project policies yet. Export and Play can still use Low, Balanced, and High.
          </p>
        ) : (
          <>
            <div className="grid gap-3 @3xl:grid-cols-[14rem_minmax(0,1fr)]">
              <div className="space-y-2">
                {policies.map((policy) => (
                  <button
                    key={policy.id}
                    type="button"
                    className={`w-full rounded border px-3 py-2 text-left text-sm ${
                      selectedPolicy?.id === policy.id
                        ? 'bg-muted font-medium'
                        : 'hover:bg-muted/50'
                    }`}
                    onClick={() => setSelectedPolicyId(policy.id)}
                  >
                    <div>{policy.label}</div>
                    <div className="text-xs font-normal text-muted-foreground">{policy.id}</div>
                  </button>
                ))}
              </div>
              {selectedPolicy ? (
                <div className="space-y-4 rounded border p-4">
                  <div className="grid gap-3 @xl:grid-cols-2">
                    <Label className="gap-1">
                      Name
                      <Input
                        value={selectedPolicy.label}
                        onChange={(event) => {
                          const label = event.currentTarget.value;
                          const duplicate = policies.some(
                            (policy) =>
                              policy.id !== selectedPolicy.id &&
                              policy.label.trim().toLowerCase() === label.trim().toLowerCase(),
                          );
                          if (!label.trim() || duplicate) return;
                          updatePolicy(
                            selectedPolicy.id,
                            (policy) => ({ ...policy, label }),
                            `Rename ${selectedPolicy.label}`,
                          );
                        }}
                      />
                    </Label>
                    <Label className="gap-1">
                      Base preset
                      <select
                        className="h-9 rounded border bg-background px-2 text-sm"
                        value={selectedPolicy.basePreset}
                        onChange={(event) =>
                          updatePolicy(
                            selectedPolicy.id,
                            (policy) => ({
                              ...policy,
                              basePreset: event.currentTarget.value as AssetMemoryBuiltinPreset,
                            }),
                            `Change ${selectedPolicy.label} base preset`,
                          )
                        }
                      >
                        {assetMemoryBuiltinPresetValues.map((preset) => (
                          <option key={preset} value={preset}>
                            {preset[0]!.toUpperCase() + preset.slice(1)}
                          </option>
                        ))}
                      </select>
                    </Label>
                  </div>

                  <div className="space-y-3">
                    {byteFields.map(([field, label]) => {
                      const override = selectedPolicy.overrides[field];
                      const overrideStatus =
                        override !== undefined
                          ? 'Absolute override'
                          : 'Inherited from target preset';
                      return (
                        <div
                          key={field}
                          className="grid gap-2 @xl:grid-cols-[minmax(0,1fr)_7rem_9rem] @xl:items-center"
                        >
                          <div>
                            <div className="text-sm font-medium">{label}</div>
                            <div className="text-xs text-muted-foreground">{overrideStatus}</div>
                          </div>
                          <label className="flex items-center gap-2 text-xs">
                            <Switch
                              checked={override !== undefined}
                              onCheckedChange={(checked) => setByteOverride(field, checked)}
                            />
                            Override
                          </label>
                          <Input
                            aria-label={`${label} MiB`}
                            type="number"
                            min={field.startsWith('warm') ? 0 : 1}
                            step={field.startsWith('warm') ? '0.01' : '1'}
                            disabled={override === undefined}
                            value={override === undefined ? '' : override / ASSET_MEMORY_MIB}
                            onChange={(event) => {
                              const mibValue = Number(event.currentTarget.value);
                              const minimum = field.startsWith('warm') ? 0 : Number.MIN_VALUE;
                              if (!Number.isFinite(mibValue) || mibValue < minimum) return;
                              const rawBytes = mibValue * ASSET_MEMORY_MIB;
                              const bytes = field.startsWith('warm')
                                ? Math.round(rawBytes)
                                : rawBytes;
                              if (!Number.isSafeInteger(bytes)) return;
                              updatePolicy(
                                selectedPolicy.id,
                                (policy) => ({
                                  ...policy,
                                  overrides: { ...policy.overrides, [field]: bytes },
                                }),
                                `Update ${selectedPolicy.label} ${field}`,
                              );
                            }}
                          />
                        </div>
                      );
                    })}
                  </div>

                  <div className="overflow-x-auto rounded border">
                    <table className="w-full min-w-[42rem] text-left text-xs">
                      <thead className="bg-muted/50 text-muted-foreground">
                        <tr>
                          <th className="px-2 py-2 font-medium">Target</th>
                          <th className="px-2 py-2 font-medium">Prepared CPU</th>
                          <th className="px-2 py-2 font-medium">GPU</th>
                          <th className="px-2 py-2 font-medium">Audio</th>
                          <th className="px-2 py-2 font-medium">Temporary</th>
                          <th className="px-2 py-2 font-medium">Warm CPU</th>
                          <th className="px-2 py-2 font-medium">Warm GPU</th>
                          <th className="px-2 py-2 font-medium">Warm audio</th>
                        </tr>
                      </thead>
                      <tbody>
                        {resolutions.map(({ label, value }) => (
                          <tr key={label} className="border-t">
                            <td className="px-2 py-2 font-medium">{label}</td>
                            <td className="px-2 py-2">
                              {formatAssetMemoryMiB(value.preparedCpuBytes)}
                            </td>
                            <td className="px-2 py-2">{formatAssetMemoryMiB(value.gpuBytes)}</td>
                            <td className="px-2 py-2">{formatAssetMemoryMiB(value.audioBytes)}</td>
                            <td className="px-2 py-2">
                              {formatAssetMemoryMiB(value.temporaryBytes)}
                            </td>
                            <td className="px-2 py-2">
                              {formatAssetMemoryMiB(value.warmPreparedCpuBytes)}
                            </td>
                            <td className="px-2 py-2">
                              {formatAssetMemoryMiB(value.warmGpuBytes)}
                            </td>
                            <td className="px-2 py-2">
                              {formatAssetMemoryMiB(value.warmAudioBytes)}
                            </td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>

                  {references.length > 0 ? (
                    <p className="text-xs text-muted-foreground">
                      Used by export profile{references.length === 1 ? '' : 's'}:{' '}
                      {references.map((profile) => profile.label).join(', ')}. Change those
                      references before deleting this policy.
                    </p>
                  ) : null}
                  <div className="flex flex-wrap justify-end gap-2">
                    <Button type="button" size="sm" variant="outline" onClick={duplicatePolicy}>
                      Duplicate
                    </Button>
                    <Button
                      type="button"
                      size="sm"
                      variant="outline"
                      disabled={references.length > 0}
                      onClick={deletePolicy}
                    >
                      Delete
                    </Button>
                  </div>
                </div>
              ) : null}
            </div>
          </>
        )}
      </CardContent>
    </Card>
  );
}

const systemLayoutRoleLabels: Record<SystemLayoutRole, string> = {
  title: 'Title screen',
  'game-hud': 'Game HUD',
  'pause-menu': 'Pause menu',
  'save-menu': 'Save menu',
  'load-menu': 'Load menu',
  'settings-menu': 'Settings menu',
  'text-log': 'Text log',
  modal: 'Modal dialog',
  'debug-overlay': 'Debug overlay',
  'command-builder': 'Command builder',
  'scene-text': 'Scene text',
  'scene-choice': 'Scene choice',
  dialogue: 'Dialogue',
  licenses: 'Licenses',
};

export function ProjectSettingsEditor({ tab }: WorkbenchEditorProps) {
  const { t } = useTranslation('workspace');
  const scrollRef = useRef<HTMLDivElement | null>(null);
  const [noticeValidationError, setNoticeValidationError] = useState<string | null>(null);
  const [noticeAddPending, setNoticeAddPending] = useState(false);
  const noticeAddInFlight = useRef(false);
  const sourceEditors = useSourceEditorViewStateRefs<'startupInitScript'>();
  const projectDocument = useProjectStore((state) => state.document);
  const projectFilePath = useProjectStore((state) => state.projectFilePath);
  const settingsAutosaveError = useConfigurationAutosaveStatus(
    (state) => state.errorsByOwner[PROJECT_SETTINGS_SAVE_UNIT_ID] ?? null,
  );
  const developerMode = usePreferencesStore((state) => state.developerMode);
  const nativeSession = useProjectStore((state) => state.nativeSession);
  const nativeDiagnostics = useNativeProjectDiagnostics();
  const project = useMemo(
    () => projectForEditor(projectDocument, nativeSession),
    [projectDocument, nativeSession],
  );
  const nativeSettings = useMemo(
    () => (project ? projectSettingsForEditing(project) : null),
    [project],
  );
  const settingField =
    (type: string, label: string, payload: (value: unknown) => unknown) => (value: unknown) => ({
      type,
      label,
      payload: payload(value),
      originSaveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
      persistencePolicy: 'manual-save' as const,
    });
  const displayDraft = useProjectField({
    tabId: tab.id,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/settings/display',
    label: 'Update display settings',
    value: toJsonValue(nativeSettings?.display ?? null),
    buildCommand: settingField('project.setDisplay', 'Update display settings', (value) => value),
  });
  const uiScaleDraft = useProjectField({
    tabId: tab.id,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/settings/accessibility/uiScale',
    label: 'Update UI accessibility scale',
    value: toJsonValue(nativeSettings?.accessibility.uiScale ?? null),
    buildCommand: settingField(
      'project.setAccessibilityScale',
      'Update UI accessibility scale',
      (policy) => ({ scale: 'uiScale', policy }),
    ),
  });
  const textScaleDraft = useProjectField({
    tabId: tab.id,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/settings/accessibility/textScale',
    label: 'Update text accessibility scale',
    value: toJsonValue(nativeSettings?.accessibility.textScale ?? null),
    buildCommand: settingField(
      'project.setAccessibilityScale',
      'Update text accessibility scale',
      (policy) => ({ scale: 'textScale', policy }),
    ),
  });
  const audioDraft = useProjectField({
    tabId: tab.id,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/settings/audio',
    label: 'Update project audio settings',
    value: toJsonValue(nativeSettings?.audio ?? null),
    buildCommand: settingField('project.setAudio', 'Update project audio settings', (audio) => ({
      audio,
    })),
  });
  const videoDraft = useProjectField({
    tabId: tab.id,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/settings/video',
    label: 'Update project video defaults',
    value: toJsonValue(nativeSettings?.video ?? {}),
  });
  const cursorDraft = useProjectField({
    tabId: tab.id,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/settings/cursors',
    label: 'Update Project cursors',
    value: toJsonValue(nativeSettings?.cursors ?? null),
  });
  const distributionNoticesDraft = useProjectField({
    tabId: tab.id,
    saveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
    path: '/settings/distributionNotices',
    label: 'Update distribution notices',
    value: toJsonValue(nativeSettings?.distributionNotices ?? null),
    buildCommand: settingField(
      'project.setDistributionNotices',
      'Update distribution notices',
      (notices) => ({ notices }),
    ),
  });
  const settings = nativeSettings
    ? {
        ...nativeSettings,
        display: displayDraft.value as ProjectDisplaySettings,
        accessibility: {
          uiScale: uiScaleDraft.value as ProjectAccessibilityScalePolicy,
          textScale: textScaleDraft.value as ProjectAccessibilityScalePolicy,
        },
        audio: audioDraft.value as ProjectAudioSettings,
        video: (videoDraft.value as ProjectVideoSettings | null) ?? {},
        cursors: cursorDraft.value as ProjectCursorSettings,
        distributionNotices:
          distributionNoticesDraft.value as typeof nativeSettings.distributionNotices,
      }
    : null;
  const pendingInputEntries = usePendingInputStore(
    (state) => state.entriesBySaveUnitId[PROJECT_SETTINGS_SAVE_UNIT_ID],
  );
  const pendingInputDiagnostics = useMemo(
    () =>
      collectPendingInputDiagnostics({
        entriesBySaveUnitId: pendingInputEntries
          ? { [PROJECT_SETTINGS_SAVE_UNIT_ID]: pendingInputEntries }
          : {},
      }),
    [pendingInputEntries],
  );
  const projectSettingsDiagnostics = useMemo(() => nativeDiagnostics, [nativeDiagnostics]);
  const selectorItems = useMemo(() => buildCommandPaletteItems(project, t), [project, t]);
  const entrypointItems = useMemo(
    () =>
      filterSelectorItems(selectorItems, {
        collections: ['rooms', 'scenes', 'dialogues'],
        includeActions: false,
      }),
    [selectorItems],
  );
  const layoutItems = useMemo(
    () =>
      filterSelectorItems(selectorItems, {
        collections: ['layouts'],
        includeActions: false,
      }).filter(
        (item) => item.entityId && isSystemLayoutCompatible(project?.layouts[item.entityId]?.data),
      ),
    [project, selectorItems],
  );
  const scriptItems = useMemo(
    () => filterSelectorItems(selectorItems, { collections: ['scripts'], includeActions: false }),
    [selectorItems],
  );
  const [workflowSummary, setWorkflowSummary] = useState({
    activeCount: 0,
    projectCount: 0,
    invalidProjectCount: 0,
  });
  const [workflowSummaryMessage, setWorkflowSummaryMessage] = useState<string | null>(null);
  const [entrypointSelectorOpen, setEntrypointSelectorOpen] = useState(false);
  const [bootstrapModuleSelectorOpen, setBootstrapModuleSelectorOpen] = useState(false);
  const [systemLayoutSelectorRole, setSystemLayoutSelectorRole] = useState<SystemLayoutRole | null>(
    null,
  );
  const [resolutionDialogOpen, setResolutionDialogOpen] = useState(false);
  const [resolutionWidth, setResolutionWidth] = useState('');
  const [noticePathDraft, setNoticePathDraft] = useState('');
  const [resolutionHeight, setResolutionHeight] = useState('');
  const [testingCursorId, setTestingCursorId] = useState<string | null>(null);
  const [cursorIdDrafts, setCursorIdDrafts] = useState<Record<string, string>>({});
  const [pendingCursorForceDeleteId, setPendingCursorForceDeleteId] = useState<string | null>(null);
  const [activeCategory, setActiveCategory] = useState<ProjectSettingsCategory>(() => {
    const savedState = useWorkbenchTabStateStore.getState().tabStatesById[tab.id];
    return savedState
      ? (parseProjectSettingsEditorTabState(savedState)?.activeCategory ?? 'general')
      : 'general';
  });

  useWorkbenchEditorTabState<ProjectSettingsEditorTabState>(
    tab.id,
    useMemo(
      () => ({
        schema: PROJECT_SETTINGS_EDITOR_TAB_STATE_SCHEMA,
        captureTabState: () => ({
          schema: PROJECT_SETTINGS_EDITOR_TAB_STATE_SCHEMA,
          payload: {
            activeCategory,
            scroll: captureScrollViewState(scrollRef.current),
            sourceViewStates: captureSourceEditorViewStates(sourceEditors.refs.current),
          },
        }),
        restoreTabState: (state: ProjectSettingsEditorTabState) => {
          const parsed = parseProjectSettingsEditorTabState(state);
          if (!parsed) return;
          setActiveCategory(parsed.activeCategory);
          window.requestAnimationFrame(() => {
            restoreScrollViewState(scrollRef.current, parsed.scroll);
            restoreSourceEditorViewStates(sourceEditors.refs.current, parsed.sourceViewStates);
          });
        },
      }),
      [activeCategory, sourceEditors.refs],
    ),
  );

  useEffect(
    () =>
      registerWorkbenchTargetHandler(tab.id, 'projectSettings', (target) => {
        setActiveCategory(projectSettingsCategoryForTarget(target.id));
        return false;
      }),
    [tab.id],
  );

  useEffect(() => {
    if (!projectFilePath) {
      setWorkflowSummary({ activeCount: 0, projectCount: 0, invalidProjectCount: 0 });
      return;
    }
    let canceled = false;
    void listComfyUiWorkflowLibrary({ projectFilePath, includeOverridden: true }).then(
      (response) => {
        if (!canceled) {
          const projectSource = response.summary.sources.find(
            (source) => source.source === 'project',
          );
          setWorkflowSummary({
            activeCount: response.summary.activeCount,
            projectCount: projectSource?.workflowCount ?? 0,
            invalidProjectCount: response.entries.filter(
              (entry) => entry.source === 'project' && entry.offlineStatus === 'invalid',
            ).length,
          });
          setWorkflowSummaryMessage(response.error ?? null);
        }
      },
    );
    return () => {
      canceled = true;
    };
  }, [projectFilePath]);

  if (!project || !settings)
    return (
      <div className="p-4 text-sm text-muted-foreground">
        Open a project to edit project settings.
      </div>
    );

  const currentProject = project;
  const currentSettings = settings;
  const roomEntries = Object.entries(project.rooms).map(([id, room]) => ({
    id,
    label: room.label || id,
  }));
  const imageAssets = Object.entries(project.assets)
    .filter(([, asset]) => parseAssetData(asset.data)?.kind === 'image')
    .map(([id, asset]) => ({ id, label: asset.label || id }));
  const entrypointIsRoom = project.entrypoint?.kind === 'room' ? project.entrypoint.id : null;
  const entrypointCollection = project.entrypoint ? (`${project.entrypoint.kind}s` as const) : null;
  const entrypointRecord =
    project.entrypoint && entrypointCollection
      ? project[entrypointCollection][project.entrypoint.id]
      : null;
  const relevantDiagnostics = [...projectSettingsDiagnostics, ...pendingInputDiagnostics];
  const relevantDiagnosticItems = relevantDiagnostics.map((diagnostic) => ({
    ...diagnostic,
    target: resolveProjectDiagnosticTarget(project, diagnostic.path),
  }));
  const invalidPaths = relevantDiagnostics
    .filter((diagnostic) => diagnostic.severity === 'error')
    .map((diagnostic) => diagnostic.path);
  const fieldInvalid = (path: string) =>
    invalidPaths.some((diagnosticPath) => pathsOverlap(path, diagnosticPath));
  const displayGeometry = deriveProjectDisplayGeometry(settings.display.referenceResolution);
  const parsedResolutionWidth = Number(resolutionWidth);
  const parsedResolutionHeight = Number(resolutionHeight);
  const resolutionDialogValid =
    /^\d+$/.test(resolutionWidth) &&
    /^\d+$/.test(resolutionHeight) &&
    Number.isSafeInteger(parsedResolutionWidth) &&
    Number.isSafeInteger(parsedResolutionHeight) &&
    parsedResolutionWidth > 0 &&
    parsedResolutionWidth <= MAX_REFERENCE_RESOLUTION_DIMENSION &&
    parsedResolutionHeight > 0 &&
    parsedResolutionHeight <= MAX_REFERENCE_RESOLUTION_DIMENSION;

  function setEntrypoint(target: { kind: 'room' | 'scene' | 'dialogue'; id: string } | null) {
    return commandSucceeded(
      runProjectCommand('project.setEntrypoint', { target }, 'Set project entrypoint'),
    );
  }

  function setSystemLayout(role: SystemLayoutRole, layoutId: string | null) {
    return commandSucceeded(
      runProjectCommand('project.setSystemLayout', { role, layoutId }, `Set ${role} layout`),
    );
  }

  function setDefaultInventoryLayout(layoutId: string | null) {
    return commandSucceeded(
      runProjectCommand(
        'project.replaceAtPath',
        {
          path: '/settings/inventory/defaultLayout',
          value: layoutId ? { $ref: { collection: 'layouts', id: layoutId } } : null,
        },
        'Set default Inventory Layout',
      ),
    );
  }

  function setDefaultVerbMenuLayout(layoutId: string | null) {
    return commandSucceeded(
      runProjectCommand(
        'project.replaceAtPath',
        {
          path: '/settings/interaction/defaultVerbMenuLayout',
          value: layoutId ? { $ref: { collection: 'layouts', id: layoutId } } : null,
        },
        'Set default Verb Menu Layout',
      ),
    );
  }

  function setUndefinedInteractionProgram(program: InteractionProgram | null) {
    return commandSucceeded(
      runProjectCommand(
        'project.setUndefinedInteractionProgram',
        { program },
        'Set undefined Interaction behavior',
      ),
    );
  }

  function setTitleScreen(patch: {
    titleImageId?: string | null;
    showProjectTitle?: boolean;
    showAuthor?: boolean;
    subtitle?: string;
    startLabel?: string;
  }) {
    return commandSucceeded(
      runProjectCommand('project.setTitleScreen', patch, 'Update title screen'),
    );
  }

  function setProjectIcon(assetId: string | null) {
    return commandSucceeded(runProjectCommand('project.setIcon', { assetId }, 'Set project icon'));
  }

  function setAppIdentity(patch: Partial<ProjectAppSettings>) {
    if (!settings) return false;
    const app = JSON.parse(JSON.stringify({ ...settings.app, ...patch })) as ProjectAppSettings;
    // App identity already exposes independently buffered scalar controls.
    // Preserve the semantic whole-App command for the remaining optional
    // number/asset fields; a parent /settings/app draft would overlap them.
    return commandSucceeded(runProjectCommand('project.setApp', { app }, 'Update app identity'));
  }

  function setDistributionNotices(notices: { path: string; displayName?: string }[]) {
    distributionNoticesDraft.change(toJsonValue(notices));
    // Async file-inspection workflows depend on authoritative completion;
    // preserve their barrier while the optimistic list remains visible.
    return distributionNoticesDraft.flush();
  }

  function setDisplay(display: ProjectDisplaySettings) {
    displayDraft.change(toJsonValue(display));
    return true;
  }

  function setReferenceResolution(width: number, height: number) {
    return commandSucceeded(
      runProjectCommand(
        'project.setReferenceResolution',
        { width, height },
        'Change reference resolution',
      ),
    );
  }

  function setAccessibilityScale(
    scale: 'uiScale' | 'textScale',
    policy: ProjectAccessibilityScalePolicy,
  ) {
    const field = scale === 'uiScale' ? uiScaleDraft : textScaleDraft;
    field.change(toJsonValue(policy));
    return field.flush();
  }

  function setAudio(audio: ProjectAudioSettings) {
    audioDraft.change(toJsonValue(audio));
    return audioDraft.flush();
  }

  function setVideoDefaults(next: ProjectVideoSettings) {
    const cleaned: ProjectVideoSettings = {};
    if (next.quality !== undefined) cleaned.quality = next.quality;
    if (next.maxResolution !== undefined) cleaned.maxResolution = next.maxResolution;
    videoDraft.change(toJsonValue(cleaned));
    return videoDraft.flush();
  }

  function setAudioPurpose(
    purpose: AudioPurpose,
    patch: Partial<ProjectAudioSettings['purposes'][AudioPurpose]>,
  ) {
    if (!settings) return false;
    return setAudio({
      ...settings.audio,
      purposes: {
        ...settings.audio.purposes,
        [purpose]: { ...settings.audio.purposes[purpose], ...patch },
      },
    });
  }

  function setVoiceDucking(patch: Partial<ProjectAudioSettings['voiceDucking']>) {
    if (!settings) return false;
    return setAudio({
      ...settings.audio,
      voiceDucking: { ...settings.audio.voiceDucking, ...patch },
    });
  }

  function setCursors(cursors: ProjectCursorSettings) {
    cursorDraft.change(toJsonValue(cursors));
    return true;
  }

  function setCursorDefault(semantic: keyof ProjectCursorSettings['defaults'], selection: string) {
    const target = cursorTargetFromSelection(selection);
    if (semantic !== 'hotspot' && target.kind === 'inherit') return false;
    return setCursors({
      ...currentSettings.cursors,
      defaults: {
        ...currentSettings.cursors.defaults,
        [semantic]: target,
      } as ProjectCursorSettings['defaults'],
    });
  }

  function addNamedCursor() {
    const image = imageAssets.find(({ id }) => {
      const data = parseAssetData(currentProject.assets[id]?.data);
      return (
        data?.kind === 'image' &&
        data.imageMetadata &&
        data.imageMetadata.width <= 128 &&
        data.imageMetadata.height <= 128
      );
    });
    if (!image) return false;
    let suffix = 1;
    let id = 'cursor';
    const used = new Set(currentSettings.cursors.named.map((cursor) => cursor.id));
    while (used.has(id)) id = `cursor-${++suffix}`;
    return setCursors({
      ...currentSettings.cursors,
      named: [
        ...currentSettings.cursors.named,
        {
          id,
          image: { $ref: { collection: 'assets', id: image.id } },
          hotspotX: 0,
          hotspotY: 0,
        },
      ],
    });
  }

  function updateNamedCursor(
    index: number,
    patch: Partial<ProjectCursorSettings['named'][number]>,
  ) {
    return setCursors({
      ...currentSettings.cursors,
      named: currentSettings.cursors.named.map((cursor, cursorIndex) =>
        cursorIndex === index ? { ...cursor, ...patch } : cursor,
      ),
    });
  }

  async function renameNamedCursor(fromId: string, toId: string) {
    const normalized = toId.trim();
    if (normalized === fromId) return true;
    const result = runProjectCommand(
      'project.renameNamedCursor',
      { fromId, toId: normalized },
      t('projectSettings.cursors.renameCommand', { id: fromId }),
    );
    if (await commandSucceeded(result)) {
      if (testingCursorId === fromId) setTestingCursorId(normalized);
      setCursorIdDrafts((drafts) => {
        const next = { ...drafts };
        delete next[fromId];
        return next;
      });
      return true;
    }
    setCursorIdDrafts((drafts) => ({ ...drafts, [fromId]: fromId }));
    return false;
  }

  async function removeNamedCursor(index: number, force = false) {
    const removed = currentSettings.cursors.named[index];
    if (!removed) return false;
    const result = runProjectCommand(
      'project.deleteNamedCursor',
      { cursorId: removed.id, force },
      t(
        force
          ? 'projectSettings.cursors.forceDeleteCommand'
          : 'projectSettings.cursors.deleteCommand',
        { id: removed.id },
      ),
    );
    const succeeded = await commandSucceeded(result);
    if (succeeded) {
      if (testingCursorId === removed.id) setTestingCursorId(null);
      if (pendingCursorForceDeleteId === removed.id) setPendingCursorForceDeleteId(null);
    } else if (
      !force &&
      (await result).diagnostics.some(
        (diagnostic) =>
          diagnostic.severity === 'error' && diagnostic.message.includes('Force Delete'),
      )
    ) {
      setPendingCursorForceDeleteId(removed.id);
    }
    return succeeded;
  }

  function openResolutionDialog() {
    if (!settings) return;
    setResolutionWidth(String(settings.display.referenceResolution.width));
    setResolutionHeight(String(settings.display.referenceResolution.height));
    setResolutionDialogOpen(true);
  }

  function setRoomNavigationTransition(transition: RoomNavigationTransition) {
    if (!settings) return false;
    return commandSucceeded(
      runProjectCommand(
        'project.setRoomNavigationTransition',
        {
          transition,
        },
        'Update room navigation transition',
      ),
    );
  }

  function setRoomNavigationTransitionKind(kind: RoomNavigationTransition['kind']) {
    if (!settings) return false;
    const current = settings.presentation.roomNavigationTransition;
    return setRoomNavigationTransition(changeRoomNavigationKind(current, kind));
  }

  function openWorkflowManager() {
    navigateToWorkbenchTarget({ tab: buildComfyUiWorkflowsTab() });
  }

  const localizedProjectSettingsCategories = projectSettingsCategories.map((category) => {
    if (
      category.id === 'profiles' ||
      category.id === 'input-actions' ||
      category.id === 'rollback' ||
      category.id === 'cursors'
    ) {
      return {
        ...category,
        label: t(category.label),
        description: category.description ? t(category.description) : undefined,
      };
    }
    if (category.id === 'distribution-notices') {
      return {
        ...category,
        label: t('projectSettings.distributionNotices.categoryLabel'),
        description: t('projectSettings.distributionNotices.categoryDescription'),
      };
    }
    return category;
  });

  return (
    <CategorizedEditorLayout
      categories={localizedProjectSettingsCategories}
      activeCategory={activeCategory}
      onCategoryChange={setActiveCategory}
      navigationLabel="Project settings categories"
      contentRef={scrollRef}
      showActiveDescription={false}
      header={
        <h2 className="truncate text-lg font-semibold">
          {localizedProjectSettingsCategories.find((category) => category.id === activeCategory)
            ?.label ?? 'General'}
        </h2>
      }
    >
      {settingsAutosaveError ? (
        <p role="alert" className="px-2 text-xs text-destructive break-words">
          {t('projectSettings.autosaveFailed')}: {settingsAutosaveError}
        </p>
      ) : null}
      {activeCategory === 'general' ? (
        <>
          <Card size="sm" data-workbench-anchor="projectSettings.metadata">
            <CardContent className="grid gap-1">
              <div className="grid grid-cols-[6rem_minmax(0,1fr)] items-center gap-2">
                <Label className="whitespace-nowrap" htmlFor="project-title">
                  Project title
                </Label>
                <ProjectFieldInput
                  id="project-title"
                  aria-invalid={fieldInvalid('/project/name')}
                  data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/project/name']}
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/project/name"
                  label="Update project title"
                  value={project.project.name}
                />
              </div>
              {window.sessionStorage.getItem('noveltea-field-benchmark-baseline') === 'enabled' ? (
                <PackagedReactInputBaseline />
              ) : null}
              <div className="grid grid-cols-[6rem_minmax(0,1fr)] items-center gap-2">
                <Label className="whitespace-nowrap" htmlFor="project-version">
                  Version
                </Label>
                <ProjectFieldInput
                  id="project-version"
                  aria-invalid={fieldInvalid('/project/version')}
                  data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/project/version']}
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/project/version"
                  label="Update project version"
                  value={project.project.version}
                />
              </div>
              <div className="grid grid-cols-[6rem_minmax(0,1fr)] items-center gap-2">
                <Label className="whitespace-nowrap" htmlFor="project-author">
                  Author
                </Label>
                <ProjectFieldInput
                  id="project-author"
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/project/author"
                  label="Update project author"
                  value={project.project.author}
                />
              </div>
              <div className="grid grid-cols-[6rem_minmax(0,1fr)] items-center gap-2">
                <Label className="whitespace-nowrap" htmlFor="project-description">
                  Description
                </Label>
                <ProjectFieldInput
                  id="project-description"
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/project/description"
                  label="Update project description"
                  value={project.project.description}
                />
              </div>
              {developerMode ? (
                <div className="grid grid-cols-[6rem_minmax(0,1fr)] items-center gap-2">
                  <span className="text-xs font-medium">Project ID</span>
                  <code className="truncate text-xs text-muted-foreground">
                    {project.project.id}
                  </code>
                </div>
              ) : null}
            </CardContent>
          </Card>

          <Card data-workbench-anchor="projectSettings.startup">
            <CardHeader>
              <CardTitle>Startup</CardTitle>
              <CardDescription>{t('selectors.entrypoint.description')}</CardDescription>
            </CardHeader>
            <CardContent className="space-y-3">
              <div className="space-y-2">
                <Label>Project entrypoint</Label>
                <div className="flex flex-wrap gap-2">
                  <Button
                    type="button"
                    variant="outline"
                    className="h-8 min-w-64 justify-start px-2 text-left text-xs font-normal"
                    aria-invalid={fieldInvalid('/entrypoint')}
                    data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/entrypoint']}
                    onClick={() => setEntrypointSelectorOpen(true)}
                  >
                    <span className="truncate">
                      {project.entrypoint && entrypointRecord
                        ? `${entrypointRecord.label || project.entrypoint.id} (${project.entrypoint.kind}/${project.entrypoint.id})`
                        : t('selectors.none.entrypoint')}
                    </span>
                  </Button>
                  {project.entrypoint ? (
                    <Button size="sm" variant="outline" onClick={() => setEntrypoint(null)}>
                      {t('selectors.clear')}
                    </Button>
                  ) : null}
                </div>
                {roomEntries.length === 0 ? (
                  <p className="text-xs text-muted-foreground">
                    Create a room before choosing a runtime-exportable entrypoint.
                  </p>
                ) : null}
              </div>
              <div className="space-y-2">
                <Label>Bootstrap Module</Label>
                <Button
                  type="button"
                  variant="outline"
                  className="h-8 min-w-64 justify-start px-2 text-left text-xs font-normal"
                  aria-invalid={fieldInvalid('/bootstrapModule')}
                  data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/bootstrapModule']}
                  onClick={() => setBootstrapModuleSelectorOpen(true)}
                >
                  <span className="truncate">
                    {project.scripts[project.bootstrapModule.$ref.id]?.label ??
                      project.bootstrapModule.$ref.id}
                  </span>
                </Button>
                <p className="text-xs text-muted-foreground">
                  Runs once in a fresh Project Lua VM before gameplay state is available.
                </p>
              </div>
            </CardContent>
          </Card>
        </>
      ) : null}

      {activeCategory === 'runtime' ? (
        <>
          <Card data-workbench-anchor="projectSettings.runtime">
            <CardHeader>
              <CardTitle>Runtime Defaults</CardTitle>
              <CardDescription>
                Built-in fallback resources are used when no project resource is selected.
              </CardDescription>
            </CardHeader>
            <CardContent className="grid gap-3 @3xl:grid-cols-2">
              <div className="space-y-2 @3xl:col-span-2">
                <div>
                  <Label>System layouts</Label>
                  <p className="mt-1 text-xs text-muted-foreground">
                    Override individual engine UI roles. Leaving a role built-in keeps the
                    engine-provided layout for that role.
                  </p>
                </div>
                <div className="grid gap-2 @3xl:grid-cols-2">
                  {systemLayoutRoleValues.map((role) => {
                    const selected = getSystemLayoutSetting(project, role);
                    const selectedLayoutId = selected?.$ref.id ?? null;
                    const selectedLayout = selectedLayoutId
                      ? project.layouts[selectedLayoutId]
                      : null;
                    return (
                      <div key={role} className="space-y-1">
                        <Label>{systemLayoutRoleLabels[role]}</Label>
                        <div className="flex gap-2">
                          <Button
                            type="button"
                            variant="outline"
                            className="h-8 min-w-0 flex-1 justify-start px-2 text-left text-xs font-normal"
                            aria-invalid={fieldInvalid(`/settings/ui/systemLayouts/${role}`)}
                            data-workbench-anchor={`projectSettings.field.systemLayout.${role}`}
                            onClick={() => setSystemLayoutSelectorRole(role)}
                          >
                            <span className="truncate">
                              {selectedLayoutId
                                ? `${selectedLayout?.label || selectedLayoutId} (${selectedLayoutId})`
                                : `Built-in ${systemLayoutRoleLabels[role].toLowerCase()}`}
                            </span>
                          </Button>
                          {selectedLayoutId ? (
                            <Button
                              type="button"
                              size="sm"
                              variant="outline"
                              onClick={() => setSystemLayout(role, null)}
                            >
                              {t('selectors.clear')}
                            </Button>
                          ) : null}
                        </div>
                      </div>
                    );
                  })}
                </div>
              </div>
              <div className="space-y-1">
                <Label>Typography</Label>
                <p className="text-xs text-muted-foreground">
                  Manage Font Families, Text Styles, and the project fallback stack in Typography.
                </p>
                <Button
                  type="button"
                  size="sm"
                  variant="outline"
                  onClick={() => navigateToWorkbenchTarget({ tab: buildTypographyTab() })}
                >
                  Open Typography
                </Button>
              </div>
              <div className="space-y-1">
                <Label htmlFor="default-inventory-layout">Default Inventory Layout</Label>
                <select
                  id="default-inventory-layout"
                  className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                  value={settings.inventory.defaultLayout?.$ref.id ?? '__built_in__'}
                  onChange={(event) =>
                    setDefaultInventoryLayout(
                      event.currentTarget.value === '__built_in__'
                        ? null
                        : event.currentTarget.value,
                    )
                  }
                >
                  <option value="__built_in__">Built-in compact Inventory Layout</option>
                  {Object.values(project.layouts).map((layout) => (
                    <option key={layout.id} value={layout.id}>
                      {layout.label} ({layout.id})
                    </option>
                  ))}
                </select>
              </div>
              <ProjectInventoryContentsEditor project={project} tabId={tab.id} />
              <div className="space-y-1">
                <Label htmlFor="default-verb-menu-layout">Default Verb Menu Layout</Label>
                <select
                  id="default-verb-menu-layout"
                  className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                  value={settings.interaction.defaultVerbMenuLayout?.$ref.id ?? '__built_in__'}
                  onChange={(event) =>
                    setDefaultVerbMenuLayout(
                      event.currentTarget.value === '__built_in__'
                        ? null
                        : event.currentTarget.value,
                    )
                  }
                >
                  <option value="__built_in__">Built-in anchored Verb Menu Layout</option>
                  {Object.values(project.layouts).map((layout) => (
                    <option key={layout.id} value={layout.id}>
                      {layout.label} ({layout.id})
                    </option>
                  ))}
                </select>
              </div>
            </CardContent>
          </Card>
          <SessionStagesEditor project={project} />
          <Card data-workbench-anchor="projectSettings.undefinedInteraction">
            <CardHeader>
              <CardTitle>Undefined Interaction Behavior</CardTitle>
              <CardDescription>
                Optional project-wide fallback after a Verb default declines a complete command. If
                omitted, the engine emits its localized undefined-interaction response.
              </CardDescription>
            </CardHeader>
            <CardContent className="space-y-3">
              <label className="flex items-center gap-2 text-sm font-medium">
                <input
                  type="checkbox"
                  checked={project.undefinedInteractionProgram !== null}
                  onChange={(event) =>
                    setUndefinedInteractionProgram(
                      event.currentTarget.checked ? defaultInteractionProgram() : null,
                    )
                  }
                />
                Use project fallback behavior
              </label>
              {project.undefinedInteractionProgram ? (
                <InteractionProgramEditor
                  value={project.undefinedInteractionProgram}
                  project={project}
                  onChange={setUndefinedInteractionProgram}
                />
              ) : null}
            </CardContent>
          </Card>
        </>
      ) : null}

      {activeCategory === 'runtime' ? (
        <DialogueMetadataSettingsEditor project={project} tabId={tab.id} />
      ) : null}

      {activeCategory === 'profiles' ? (
        <PlayerProfileSettingsEditor project={project} tabId={tab.id} />
      ) : null}

      {activeCategory === 'input-actions' ? (
        <InputActionSettingsEditor project={project} tabId={tab.id} />
      ) : null}

      {activeCategory === 'rollback' ? (
        <RollbackPolicyEditor project={project} tabId={tab.id} fieldInvalid={fieldInvalid} />
      ) : null}

      {activeCategory === 'asset-memory' ? (
        <AssetMemoryPoliciesEditor project={project} tabId={tab.id} />
      ) : null}

      {activeCategory === 'display' ? (
        <Card data-workbench-anchor="projectSettings.display">
          <CardHeader>
            <CardTitle>Display & Accessibility</CardTitle>
            <CardDescription>
              Define the authored world canvas, raster policy, presentation bars, and player scaling
              ranges.
            </CardDescription>
          </CardHeader>
          <CardContent className="space-y-5">
            <ProjectFieldError field={displayDraft} />
            <ProjectFieldError field={uiScaleDraft} />
            <ProjectFieldError field={textScaleDraft} />
            <div className="grid gap-3 @3xl:grid-cols-2">
              <div className="space-y-2 rounded-md border p-3 @3xl:col-span-2">
                <div className="flex flex-wrap items-start justify-between gap-3">
                  <div>
                    <Label>Reference resolution</Label>
                    <div className="mt-1 font-mono text-sm">
                      <span
                        aria-invalid={fieldInvalid('/settings/display/referenceResolution/width')}
                        data-workbench-anchor={
                          PROJECT_SETTINGS_FIELD_ANCHORS[
                            '/settings/display/referenceResolution/width'
                          ]
                        }
                      >
                        {settings.display.referenceResolution.width}
                      </span>
                      {' × '}
                      <span
                        aria-invalid={fieldInvalid('/settings/display/referenceResolution/height')}
                        data-workbench-anchor={
                          PROJECT_SETTINGS_FIELD_ANCHORS[
                            '/settings/display/referenceResolution/height'
                          ]
                        }
                      >
                        {settings.display.referenceResolution.height}
                      </span>
                    </div>
                    <p className="mt-1 text-xs text-muted-foreground">
                      {displayGeometry
                        ? `Derived ${displayGeometry.aspectRatio.width}:${displayGeometry.aspectRatio.height} aspect ratio · ${displayGeometry.orientation}`
                        : 'Aspect ratio and orientation are unavailable until both dimensions are valid.'}
                    </p>
                  </div>
                  <Button type="button" size="sm" variant="outline" onClick={openResolutionDialog}>
                    Change Reference Resolution...
                  </Button>
                </div>
              </div>
              <div className="space-y-1">
                <Label htmlFor="world-raster-policy">World raster policy</Label>
                <select
                  id="world-raster-policy"
                  className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                  aria-invalid={fieldInvalid('/settings/display/worldRasterPolicy')}
                  data-workbench-anchor={
                    PROJECT_SETTINGS_FIELD_ANCHORS['/settings/display/worldRasterPolicy']
                  }
                  value={settings.display.worldRasterPolicy}
                  onChange={(event) =>
                    setDisplay({
                      ...settings.display,
                      worldRasterPolicy: event.currentTarget
                        .value as ProjectDisplaySettings['worldRasterPolicy'],
                    })
                  }
                >
                  {!['capped', 'native'].includes(settings.display.worldRasterPolicy) ? (
                    <option value={settings.display.worldRasterPolicy}>
                      Invalid: {settings.display.worldRasterPolicy}
                    </option>
                  ) : null}
                  <option value="capped">Capped</option>
                  <option value="native">Native</option>
                </select>
                <p className="text-xs text-muted-foreground">
                  Capped limits world raster density; native follows output density.
                </p>
              </div>
              <div className="space-y-1">
                <Label htmlFor="display-bar-color">Presentation bar color</Label>
                <Input
                  id="display-bar-color"
                  aria-invalid={fieldInvalid('/settings/display/barColor')}
                  data-workbench-anchor={
                    PROJECT_SETTINGS_FIELD_ANCHORS['/settings/display/barColor']
                  }
                  value={settings.display.barColor}
                  onChange={(event) =>
                    setDisplay({ ...settings.display, barColor: event.currentTarget.value })
                  }
                />
              </div>
            </div>

            {(['uiScale', 'textScale'] as const).map((scale) => {
              const policy = settings.accessibility[scale];
              const label = scale === 'uiScale' ? 'UI scale' : 'Text scale';
              const basePath = `/settings/accessibility/${scale}`;
              return (
                <div key={scale} className="space-y-3 rounded-md border p-3">
                  <div className="flex items-center justify-between gap-3">
                    <div>
                      <Label>{label}</Label>
                      <p className="text-xs text-muted-foreground">
                        {policy.enabled
                          ? 'Players may choose a value inside this range.'
                          : 'Disabled policies use 1.0 while retaining the authored range.'}
                      </p>
                    </div>
                    <label className="flex items-center gap-2 text-xs">
                      <Switch
                        checked={policy.enabled}
                        aria-invalid={fieldInvalid(`${basePath}/enabled`)}
                        data-workbench-anchor={
                          PROJECT_SETTINGS_FIELD_ANCHORS[`${basePath}/enabled`]
                        }
                        onCheckedChange={(enabled) =>
                          setAccessibilityScale(scale, { ...policy, enabled })
                        }
                      />
                      Enabled
                    </label>
                  </div>
                  <div className="grid gap-3 @3xl:grid-cols-2">
                    <div className="space-y-1">
                      <Label htmlFor={`${scale}-minimum`}>{label} minimum</Label>
                      <PendingDecimalInput
                        id={`${scale}-minimum`}
                        path={`${basePath}/minimum`}
                        value={policy.minimum}
                        invalid={fieldInvalid(`${basePath}/minimum`)}
                        onCommit={(minimum) => setAccessibilityScale(scale, { ...policy, minimum })}
                      />
                    </div>
                    <div className="space-y-1">
                      <Label htmlFor={`${scale}-maximum`}>{label} maximum</Label>
                      <PendingDecimalInput
                        id={`${scale}-maximum`}
                        path={`${basePath}/maximum`}
                        value={policy.maximum}
                        invalid={fieldInvalid(`${basePath}/maximum`)}
                        onCommit={(maximum) => setAccessibilityScale(scale, { ...policy, maximum })}
                      />
                    </div>
                  </div>
                </div>
              );
            })}
          </CardContent>
        </Card>
      ) : null}

      {activeCategory === 'display' ? (
        <Card data-workbench-anchor="projectSettings.video">
          <CardHeader>
            <CardTitle>{t('videoEncoding.projectDefaultsTitle')}</CardTitle>
            <CardDescription>{t('videoEncoding.projectDefaultsDescription')}</CardDescription>
          </CardHeader>
          <CardContent className="space-y-4">
            <ProjectFieldError field={videoDraft} />
            <div className="grid gap-3 @3xl:grid-cols-2">
              <div className="space-y-1">
                <Label htmlFor="project-video-quality">{t('videoEncoding.qualityLabel')}</Label>
                <select
                  id="project-video-quality"
                  className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                  value={settings.video.quality ?? DEFAULT_VIDEO_QUALITY}
                  onChange={(event) => {
                    const value = event.currentTarget.value as VideoQuality;
                    void setVideoDefaults({
                      ...settings.video,
                      quality: value === DEFAULT_VIDEO_QUALITY ? undefined : value,
                    });
                  }}
                >
                  {videoQualityValues.map((quality) => (
                    <option key={quality} value={quality}>
                      {t(`videoEncoding.quality.${quality}`)}
                    </option>
                  ))}
                </select>
                <p className="text-xs text-muted-foreground">
                  {t('videoEncoding.effectiveQuality', {
                    value: t(
                      `videoEncoding.quality.${settings.video.quality ?? DEFAULT_VIDEO_QUALITY}`,
                    ),
                    origin: t(
                      `videoEncoding.origin.${settings.video.quality ? 'project' : 'default'}`,
                    ),
                  })}
                </p>
              </div>

              <div className="space-y-1">
                <Label htmlFor="project-video-max-resolution">
                  {t('videoEncoding.maxResolutionLabel')}
                </Label>
                <select
                  id="project-video-max-resolution"
                  className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                  value={(() => {
                    const current = settings.video.maxResolution ?? DEFAULT_VIDEO_MAX_RESOLUTION;
                    if (current.kind === 'preset') return `preset:${current.preset}`;
                    return current.kind;
                  })()}
                  onChange={(event) => {
                    const key = event.currentTarget.value;
                    let nextMax: VideoMaxResolution | undefined;
                    if (key === 'project') nextMax = undefined;
                    else if (key === 'source') nextMax = { kind: 'source' };
                    else if (key === 'custom') {
                      const prev = settings.video.maxResolution;
                      nextMax =
                        prev?.kind === 'custom'
                          ? prev
                          : {
                              kind: 'custom',
                              width: settings.display.referenceResolution.width,
                              height: settings.display.referenceResolution.height,
                            };
                    } else if (key.startsWith('preset:')) {
                      nextMax = {
                        kind: 'preset',
                        preset: key.slice(
                          'preset:'.length,
                        ) as (typeof videoMaxResolutionPresetValues)[number],
                      };
                    }
                    void setVideoDefaults({ ...settings.video, maxResolution: nextMax });
                  }}
                >
                  <option value="project">
                    {t('videoEncoding.maxResolution.projectWithSize', {
                      width: settings.display.referenceResolution.width,
                      height: settings.display.referenceResolution.height,
                    })}
                  </option>
                  <option value="source">{t('videoEncoding.maxResolution.source')}</option>
                  {videoMaxResolutionPresetValues.map((preset) => {
                    const bounds = VIDEO_MAX_RESOLUTION_PRESET_BOUNDS[preset];
                    return (
                      <option key={preset} value={`preset:${preset}`}>
                        {t('videoEncoding.maxResolution.presetWithSize', {
                          preset,
                          width: bounds.width,
                          height: bounds.height,
                        })}
                      </option>
                    );
                  })}
                  <option value="custom">{t('videoEncoding.maxResolution.custom')}</option>
                </select>
                <p className="text-xs text-muted-foreground">
                  {t('videoEncoding.projectMaxResolutionHint')}
                </p>
              </div>
            </div>

            {settings.video.maxResolution?.kind === 'custom' ? (
              <div className="grid gap-3 rounded-md border bg-muted/20 p-3 @3xl:grid-cols-2">
                <div className="space-y-1">
                  <Label htmlFor="project-video-custom-width">
                    {t('videoEncoding.customWidthLabel')}
                  </Label>
                  <Input
                    id="project-video-custom-width"
                    type="number"
                    min={1}
                    max={VIDEO_MAX_RESOLUTION_DIMENSION}
                    value={settings.video.maxResolution.width}
                    onChange={(event) => {
                      const width = Number(event.currentTarget.value);
                      if (
                        !Number.isInteger(width) ||
                        width < 1 ||
                        width > VIDEO_MAX_RESOLUTION_DIMENSION ||
                        settings.video.maxResolution?.kind !== 'custom'
                      )
                        return;
                      void setVideoDefaults({
                        ...settings.video,
                        maxResolution: {
                          kind: 'custom',
                          width,
                          height: settings.video.maxResolution.height,
                        },
                      });
                    }}
                  />
                </div>
                <div className="space-y-1">
                  <Label htmlFor="project-video-custom-height">
                    {t('videoEncoding.customHeightLabel')}
                  </Label>
                  <Input
                    id="project-video-custom-height"
                    type="number"
                    min={1}
                    max={VIDEO_MAX_RESOLUTION_DIMENSION}
                    value={settings.video.maxResolution.height}
                    onChange={(event) => {
                      const height = Number(event.currentTarget.value);
                      if (
                        !Number.isInteger(height) ||
                        height < 1 ||
                        height > VIDEO_MAX_RESOLUTION_DIMENSION ||
                        settings.video.maxResolution?.kind !== 'custom'
                      )
                        return;
                      void setVideoDefaults({
                        ...settings.video,
                        maxResolution: {
                          kind: 'custom',
                          width: settings.video.maxResolution.width,
                          height,
                        },
                      });
                    }}
                  />
                </div>
              </div>
            ) : null}

            {(settings.video.quality ?? DEFAULT_VIDEO_QUALITY) === 'lossless' ? (
              <p className="rounded-md border border-amber-500/40 bg-amber-500/10 p-2 text-xs text-foreground">
                {t('videoEncoding.losslessNote')}
              </p>
            ) : null}
          </CardContent>
        </Card>
      ) : null}

      {activeCategory === 'audio' ? (
        <Card>
          <CardHeader>
            <CardTitle>Voice-only locales</CardTitle>
          </CardHeader>
          <CardContent>
            <Button
              variant="outline"
              onClick={() =>
                navigateToWorkbenchTarget({
                  tab: buildLocalizationTab(),
                  target: { id: 'localization.audioLocales' },
                })
              }
            >
              Manage voice-only locales in Localization
            </Button>
          </CardContent>
        </Card>
      ) : null}

      {activeCategory === 'audio' ? (
        <Card data-workbench-anchor="projectSettings.audio">
          <ProjectFieldError field={audioDraft} />
          <CardHeader>
            <CardTitle>Audio Mix</CardTitle>
            <CardDescription>
              Configure the authored default mix by semantic Purpose. Runtime previews consume these
              settings through the same compiled-project audio contract as exported games.
            </CardDescription>
          </CardHeader>
          <CardContent className="space-y-5">
            <div className="space-y-2">
              {audioPurposeValues.map((purpose) => {
                const mix = settings.audio.purposes[purpose];
                const basePath = `/settings/audio/purposes/${purpose}`;
                return (
                  <div
                    key={purpose}
                    className="grid gap-3 rounded-md border p-3 @3xl:grid-cols-[minmax(8rem,1fr)_minmax(10rem,1fr)_auto] @3xl:items-center"
                  >
                    <div>
                      <Label>{AUDIO_PURPOSE_LABELS[purpose]}</Label>
                      <p className="text-xs text-muted-foreground">
                        {purpose === 'ui-sound'
                          ? 'Disposable shell/UI feedback; never a gameplay blocker.'
                          : purpose === 'voice'
                            ? 'Dialogue and other spoken playback.'
                            : purpose === 'sound-effect'
                              ? 'Gameplay sound effects and synchronized cues.'
                              : 'Reconstructible desired loops and transient playback.'}
                      </p>
                    </div>
                    <div className="space-y-1">
                      <Label htmlFor={`audio-${purpose}-volume`}>
                        {AUDIO_PURPOSE_LABELS[purpose]} volume
                      </Label>
                      <PendingDecimalInput
                        id={`audio-${purpose}-volume`}
                        path={`${basePath}/volume`}
                        value={mix.volume}
                        invalid={fieldInvalid(`${basePath}/volume`)}
                        onCommit={(volume) => setAudioPurpose(purpose, { volume })}
                      />
                    </div>
                    <label className="flex items-center gap-2 text-xs">
                      <Switch
                        checked={mix.muted}
                        aria-invalid={fieldInvalid(`${basePath}/muted`)}
                        data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS[`${basePath}/muted`]}
                        onCheckedChange={(muted) => setAudioPurpose(purpose, { muted })}
                      />
                      {AUDIO_PURPOSE_LABELS[purpose]} muted
                    </label>
                  </div>
                );
              })}
            </div>

            <div className="space-y-3 rounded-md border p-3">
              <div className="flex items-start justify-between gap-3">
                <div>
                  <Label>Voice ducking</Label>
                  <p className="text-xs text-muted-foreground">
                    Optionally reduce Music and Ambience while Voice playback is active.
                  </p>
                </div>
                <label className="flex items-center gap-2 text-xs">
                  <Switch
                    checked={settings.audio.voiceDucking.enabled}
                    aria-invalid={fieldInvalid('/settings/audio/voiceDucking/enabled')}
                    data-workbench-anchor={
                      PROJECT_SETTINGS_FIELD_ANCHORS['/settings/audio/voiceDucking/enabled']
                    }
                    onCheckedChange={(enabled) => setVoiceDucking({ enabled })}
                  />
                  Enabled
                </label>
              </div>
              <div className="grid gap-3 @3xl:grid-cols-2">
                <div className="space-y-1">
                  <Label htmlFor="audio-duck-music">Music gain while Voice is active</Label>
                  <PendingDecimalInput
                    id="audio-duck-music"
                    path="/settings/audio/voiceDucking/musicGain"
                    value={settings.audio.voiceDucking.musicGain}
                    invalid={fieldInvalid('/settings/audio/voiceDucking/musicGain')}
                    onCommit={(musicGain) => setVoiceDucking({ musicGain })}
                  />
                </div>
                <div className="space-y-1">
                  <Label htmlFor="audio-duck-ambience">Ambience gain while Voice is active</Label>
                  <PendingDecimalInput
                    id="audio-duck-ambience"
                    path="/settings/audio/voiceDucking/ambienceGain"
                    value={settings.audio.voiceDucking.ambienceGain}
                    invalid={fieldInvalid('/settings/audio/voiceDucking/ambienceGain')}
                    onCommit={(ambienceGain) => setVoiceDucking({ ambienceGain })}
                  />
                </div>
              </div>
              <div className="grid gap-3 @3xl:grid-cols-3">
                {(
                  [
                    ['attackMs', 80, 5000],
                    ['holdMs', 100, 5000],
                    ['releaseMs', 350, 10000],
                  ] as const
                ).map(([key, defaultValue, max]) => {
                  const path = `/settings/audio/voiceDucking/${key}`;
                  const id = `audio-duck-${key}`;
                  return (
                    <div className="space-y-1" key={key}>
                      <Label htmlFor={id}>{t(`projectSettings.voiceDucking.${key}`)}</Label>
                      <PendingNumberInput
                        id={id}
                        path={path}
                        value={settings.audio.voiceDucking[key] ?? defaultValue}
                        invalid={fieldInvalid(path)}
                        onCommit={(value) =>
                          value !== undefined && value >= 0 && value <= max
                            ? setVoiceDucking({ [key]: value })
                            : false
                        }
                      />
                    </div>
                  );
                })}
              </div>
            </div>
          </CardContent>
        </Card>
      ) : null}

      {activeCategory === 'cursors' ? (
        <div className="space-y-4" data-workbench-anchor="projectSettings.cursors">
          <ProjectFieldError field={cursorDraft} />
          <Card>
            <CardHeader>
              <CardTitle>{t('projectSettings.cursors.defaultsTitle')}</CardTitle>
              <CardDescription>{t('projectSettings.cursors.defaultsDescription')}</CardDescription>
            </CardHeader>
            <CardContent className="space-y-3">
              {(['default', 'pointer', 'hotspot'] as const).map((semantic) => (
                <div
                  key={semantic}
                  className="grid items-center gap-2 @3xl:grid-cols-[8rem_minmax(0,1fr)]"
                >
                  <Label htmlFor={`cursor-default-${semantic}`}>
                    {t(`projectSettings.cursors.semantic.${semantic}`)}
                  </Label>
                  <select
                    id={`cursor-default-${semantic}`}
                    className="h-8 rounded-md border border-input bg-background px-2 text-xs"
                    value={cursorTargetSelection(settings.cursors.defaults[semantic])}
                    onChange={(event) => setCursorDefault(semantic, event.currentTarget.value)}
                  >
                    {semantic === 'hotspot' ? (
                      <option value="inherit:pointer">
                        {t('projectSettings.cursors.inheritPointer')}
                      </option>
                    ) : null}
                    <option value="none">{t('projectSettings.cursors.noneHidden')}</option>
                    {systemCursorNames.map((cursor) => (
                      <option key={cursor} value={`system:${cursor}`}>
                        {t('projectSettings.cursors.systemOption', { cursor })}
                      </option>
                    ))}
                    {settings.cursors.named.map((cursor) => (
                      <option key={cursor.id} value={`named:${cursor.id}`}>
                        {t('projectSettings.cursors.namedOption', { id: cursor.id })}
                      </option>
                    ))}
                  </select>
                </div>
              ))}
            </CardContent>
          </Card>

          <Card data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/settings/cursors']}>
            <CardHeader className="flex-row items-start justify-between gap-4">
              <div className="space-y-1">
                <CardTitle>{t('projectSettings.cursors.namedTitle')}</CardTitle>
                <CardDescription>{t('projectSettings.cursors.namedDescription')}</CardDescription>
              </div>
              <Button
                size="sm"
                variant="outline"
                disabled={
                  !imageAssets.some(({ id }) => {
                    const data = parseAssetData(project.assets[id]?.data);
                    return (
                      data?.kind === 'image' &&
                      data.imageMetadata &&
                      data.imageMetadata.width <= 128 &&
                      data.imageMetadata.height <= 128
                    );
                  })
                }
                onClick={addNamedCursor}
              >
                <Plus className="mr-1 size-3.5" /> {t('projectSettings.cursors.add')}
              </Button>
            </CardHeader>
            <CardContent className="space-y-3">
              {settings.cursors.named.length === 0 ? (
                <div className="rounded border border-dashed p-4 text-center text-xs text-muted-foreground">
                  {t('projectSettings.cursors.empty')}
                </div>
              ) : null}
              {settings.cursors.named.map((cursor, index) => {
                const asset = project.assets[cursor.image.$ref.id];
                const data = parseAssetData(asset?.data);
                const metadata = data?.kind === 'image' ? data.imageMetadata : null;
                const width = metadata?.width ?? 1;
                const height = metadata?.height ?? 1;
                return (
                  <div key={`${cursor.id}-${index}`} className="space-y-3 rounded-md border p-3">
                    <div className="flex items-start gap-3">
                      <div className="relative size-28 shrink-0 overflow-hidden rounded border bg-muted/20">
                        {asset && data?.kind === 'image' ? (
                          <AssetPreview
                            assetId={asset.id}
                            label={asset.label || asset.id}
                            data={data}
                            compact
                          />
                        ) : (
                          <div className="flex h-full items-center justify-center text-xs text-muted-foreground">
                            {t('projectSettings.cursors.missingImage')}
                          </div>
                        )}
                        {metadata ? (
                          <span
                            aria-label={t('projectSettings.cursors.hotspotAria', {
                              x: cursor.hotspotX,
                              y: cursor.hotspotY,
                            })}
                            className="pointer-events-none absolute size-2 -translate-x-1/2 -translate-y-1/2 rounded-full border border-background bg-foreground shadow"
                            style={{
                              left: `${((cursor.hotspotX + 0.5) / width) * 100}%`,
                              top: `${((cursor.hotspotY + 0.5) / height) * 100}%`,
                            }}
                          />
                        ) : null}
                      </div>
                      <div className="min-w-0 flex-1 space-y-2">
                        <div className="grid gap-2 @3xl:grid-cols-[minmax(8rem,1fr)_minmax(10rem,1fr)]">
                          <div className="space-y-1">
                            <Label htmlFor={`cursor-id-${index}`}>
                              {t('projectSettings.cursors.id')}
                            </Label>
                            <Input
                              id={`cursor-id-${index}`}
                              value={cursorIdDrafts[cursor.id] ?? cursor.id}
                              aria-invalid={fieldInvalid(`/settings/cursors/named/${index}/id`)}
                              onChange={(event) =>
                                setCursorIdDrafts((drafts) => ({
                                  ...drafts,
                                  [cursor.id]: event.currentTarget.value,
                                }))
                              }
                              onBlur={(event) =>
                                renameNamedCursor(cursor.id, event.currentTarget.value)
                              }
                              onKeyDown={(event) => {
                                if (event.key === 'Enter') event.currentTarget.blur();
                                if (event.key === 'Escape') {
                                  setCursorIdDrafts((drafts) => ({
                                    ...drafts,
                                    [cursor.id]: cursor.id,
                                  }));
                                  event.currentTarget.blur();
                                }
                              }}
                            />
                          </div>
                          <div className="space-y-1">
                            <Label htmlFor={`cursor-image-${index}`}>
                              {t('projectSettings.cursors.imageAsset')}
                            </Label>
                            <select
                              id={`cursor-image-${index}`}
                              className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                              value={cursor.image.$ref.id}
                              aria-invalid={fieldInvalid(`/settings/cursors/named/${index}/image`)}
                              onChange={(event) =>
                                updateNamedCursor(index, {
                                  image: {
                                    $ref: { collection: 'assets', id: event.currentTarget.value },
                                  },
                                })
                              }
                            >
                              {imageAssets.map((image) => (
                                <option key={image.id} value={image.id}>
                                  {image.label}
                                </option>
                              ))}
                            </select>
                          </div>
                        </div>
                        <div className="grid gap-2 @3xl:grid-cols-2">
                          <div className="space-y-1">
                            <Label htmlFor={`cursor-hotspot-x-${index}`}>
                              {t('projectSettings.cursors.hotspotX')}
                            </Label>
                            <PendingNumberInput
                              id={`cursor-hotspot-x-${index}`}
                              path={`/settings/cursors/named/${index}/hotspotX`}
                              value={cursor.hotspotX}
                              invalid={fieldInvalid(`/settings/cursors/named/${index}/hotspotX`)}
                              onCommit={(hotspotX) =>
                                updateNamedCursor(index, { hotspotX: hotspotX ?? 0 })
                              }
                            />
                          </div>
                          <div className="space-y-1">
                            <Label htmlFor={`cursor-hotspot-y-${index}`}>
                              {t('projectSettings.cursors.hotspotY')}
                            </Label>
                            <PendingNumberInput
                              id={`cursor-hotspot-y-${index}`}
                              path={`/settings/cursors/named/${index}/hotspotY`}
                              value={cursor.hotspotY}
                              invalid={fieldInvalid(`/settings/cursors/named/${index}/hotspotY`)}
                              onCommit={(hotspotY) =>
                                updateNamedCursor(index, { hotspotY: hotspotY ?? 0 })
                              }
                            />
                          </div>
                        </div>
                        <div className="text-xs text-muted-foreground">
                          {metadata
                            ? t('projectSettings.cursors.sourcePixels', {
                                width: metadata.width,
                                height: metadata.height,
                              })
                            : t('projectSettings.cursors.dimensionsUnavailable')}
                        </div>
                      </div>
                      <Button
                        size="icon-sm"
                        variant="ghost"
                        aria-label={t('projectSettings.cursors.deleteAria', { id: cursor.id })}
                        onClick={() => removeNamedCursor(index)}
                      >
                        <Trash2 className="size-3.5" />
                      </Button>
                    </div>
                    <div className="flex justify-end">
                      <Button
                        size="sm"
                        variant={testingCursorId === cursor.id ? 'secondary' : 'outline'}
                        onClick={() =>
                          setTestingCursorId(testingCursorId === cursor.id ? null : cursor.id)
                        }
                      >
                        {t('projectSettings.cursors.test')}
                      </Button>
                    </div>
                    {testingCursorId === cursor.id ? (
                      <CursorTestPad
                        assetId={cursor.image.$ref.id}
                        hotspotX={cursor.hotspotX}
                        hotspotY={cursor.hotspotY}
                      />
                    ) : null}
                  </div>
                );
              })}
            </CardContent>
          </Card>
        </div>
      ) : null}

      {activeCategory === 'title-screen' ? (
        <Card data-workbench-anchor="projectSettings.titleScreen">
          <CardHeader>
            <CardTitle>Title Screen</CardTitle>
            <CardDescription>Values consumed by the built-in title/menu layout.</CardDescription>
          </CardHeader>
          <CardContent className="grid gap-3 @3xl:grid-cols-2">
            <div className="space-y-1">
              <Label htmlFor="title-image">Title image</Label>
              <select
                id="title-image"
                className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                aria-invalid={fieldInvalid('/settings/titleScreen/titleImage')}
                data-workbench-anchor={
                  PROJECT_SETTINGS_FIELD_ANCHORS['/settings/titleScreen/titleImage']
                }
                value={settings.titleScreen.titleImage?.$ref.id ?? '__none__'}
                onChange={(event) =>
                  setTitleScreen({ titleImageId: nullableValue(event.currentTarget.value) })
                }
              >
                <option value="__none__">No title image</option>
                {imageAssets.map((asset) => (
                  <option key={asset.id} value={asset.id}>
                    {asset.label} ({asset.id})
                  </option>
                ))}
              </select>
            </div>
            <div className="space-y-1">
              <Label htmlFor="start-label">Start label</Label>
              <ProjectFieldInput
                id="start-label"
                aria-invalid={fieldInvalid('/settings/titleScreen/startLabel')}
                data-workbench-anchor={
                  PROJECT_SETTINGS_FIELD_ANCHORS['/settings/titleScreen/startLabel']
                }
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/titleScreen/startLabel"
                label="Update start label"
                value={settings.titleScreen.startLabel}
                buildCommand={(next) => ({
                  type: 'project.setTitleScreen',
                  payload: { startLabel: next },
                  label: 'Update start label',
                  originSaveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
                  persistencePolicy: 'manual-save',
                })}
              />
            </div>
            <label className="flex items-center gap-2 text-xs">
              <ProjectFieldSwitch
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/titleScreen/showProjectTitle"
                label="Show project title"
                value={settings.titleScreen.showProjectTitle}
                buildCommand={(next) => ({
                  type: 'project.setTitleScreen',
                  payload: { showProjectTitle: next },
                  label: 'Show project title',
                  originSaveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
                  persistencePolicy: 'manual-save',
                })}
              />
              Show project title
            </label>
            <label className="flex items-center gap-2 text-xs">
              <ProjectFieldSwitch
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/titleScreen/showAuthor"
                label="Show author name"
                value={settings.titleScreen.showAuthor}
                buildCommand={(next) => ({
                  type: 'project.setTitleScreen',
                  payload: { showAuthor: next },
                  label: 'Show author name',
                  originSaveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
                  persistencePolicy: 'manual-save',
                })}
              />
              Show author name
            </label>
            <div className="space-y-1 @3xl:col-span-2">
              <Label>Subtitle</Label>
              <ProjectFieldInput
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/titleScreen/subtitle"
                label="Update title screen subtitle"
                value={settings.titleScreen.subtitle}
                buildCommand={(next) => ({
                  type: 'project.setTitleScreen',
                  payload: { subtitle: next },
                  label: 'Update title screen subtitle',
                  originSaveUnitId: PROJECT_SETTINGS_SAVE_UNIT_ID,
                  persistencePolicy: 'manual-save',
                })}
              />
            </div>
          </CardContent>
        </Card>
      ) : null}

      {activeCategory === 'app-identity' ? (
        <Card data-workbench-anchor="projectSettings.packageIdentity">
          <CardHeader>
            <CardTitle>App Identity</CardTitle>
            <CardDescription>
              Stable identity and branding used by platform exports. Changing IDs after release can
              disconnect installed apps and saves.
            </CardDescription>
          </CardHeader>
          <CardContent className="grid gap-3">
            <div className="space-y-1">
              <Label htmlFor="app-display-name">Display name</Label>
              <ProjectFieldInput
                id="app-display-name"
                aria-invalid={fieldInvalid('/settings/app/displayName')}
                data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/displayName']}
                value={settings.app.displayName}
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/app/displayName"
                label="Update app display name"
              />
            </div>
            <div className="space-y-1">
              <Label htmlFor="app-short-name">Short name</Label>
              <ProjectFieldInput
                id="app-short-name"
                aria-invalid={fieldInvalid('/settings/app/shortName')}
                data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/shortName']}
                value={settings.app.shortName ?? ''}
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/app/shortName"
                label="Update app short name"
              />
            </div>
            <div className="space-y-1">
              <Label htmlFor="app-id">Application ID</Label>
              <ProjectFieldInput
                id="app-id"
                aria-invalid={fieldInvalid('/settings/app/applicationId')}
                data-workbench-anchor={
                  PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/applicationId']
                }
                className="font-mono text-[11px]"
                value={settings.app.applicationId}
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/app/applicationId"
                label="Update application ID"
              />
            </div>
            <div className="space-y-1">
              <Label htmlFor="save-namespace">Save namespace</Label>
              <ProjectFieldInput
                id="save-namespace"
                aria-invalid={fieldInvalid('/settings/app/saveNamespace')}
                data-workbench-anchor={
                  PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/saveNamespace']
                }
                className="font-mono text-[11px]"
                value={settings.app.saveNamespace}
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/app/saveNamespace"
                label="Update save namespace"
              />
            </div>
            <div className="grid grid-cols-2 gap-2">
              <div className="space-y-1">
                <Label htmlFor="app-version">Version name</Label>
                <ProjectFieldInput
                  id="app-version"
                  aria-invalid={fieldInvalid('/settings/app/versionName')}
                  data-workbench-anchor={
                    PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/versionName']
                  }
                  value={settings.app.versionName}
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/settings/app/versionName"
                  label="Update app version name"
                />
              </div>
              <div className="space-y-1">
                <Label htmlFor="app-build">Build number</Label>
                <PendingNumberInput
                  id="app-build"
                  path="/settings/app/buildNumber"
                  value={settings.app.buildNumber}
                  optional
                  invalid={fieldInvalid('/settings/app/buildNumber')}
                  onCommit={(buildNumber) => setAppIdentity({ buildNumber })}
                />
              </div>
            </div>
            <div className="space-y-1">
              <Label htmlFor="app-locale">Default locale</Label>
              <ProjectFieldInput
                id="app-locale"
                placeholder="en-US"
                aria-invalid={fieldInvalid('/settings/app/defaultLocale')}
                data-workbench-anchor={
                  PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/defaultLocale']
                }
                value={settings.app.defaultLocale ?? ''}
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/app/defaultLocale"
                label="Update default locale"
              />
            </div>
            <div className="space-y-1">
              <Label htmlFor="app-publisher">Publisher</Label>
              <ProjectFieldInput
                id="app-publisher"
                aria-invalid={fieldInvalid('/settings/app/publisher')}
                data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/publisher']}
                value={settings.app.publisher ?? ''}
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/app/publisher"
                label="Update publisher"
              />
            </div>
            <div className="space-y-1">
              <Label htmlFor="project-icon">Project icon</Label>
              <select
                id="project-icon"
                className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                aria-invalid={fieldInvalid('/settings/app/icon')}
                data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/icon']}
                value={settings.app.icon?.$ref.id ?? '__none__'}
                onChange={(event) => setProjectIcon(nullableValue(event.currentTarget.value))}
              >
                <option value="__none__">No project icon</option>
                {imageAssets.map((asset) => (
                  <option key={asset.id} value={asset.id}>
                    {asset.label} ({asset.id})
                  </option>
                ))}
              </select>
            </div>
            <div className="space-y-1">
              <Label htmlFor="launch-image">Launch image</Label>
              <select
                id="launch-image"
                className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                aria-invalid={fieldInvalid('/settings/app/launchImage')}
                data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/launchImage']}
                value={settings.app.launchImage?.$ref.id ?? '__none__'}
                onChange={(event) =>
                  setAppIdentity({
                    launchImage: nullableValue(event.currentTarget.value)
                      ? { $ref: { collection: 'assets', id: event.currentTarget.value } }
                      : null,
                  })
                }
              >
                <option value="__none__">No launch image</option>
                {imageAssets.map((asset) => (
                  <option key={asset.id} value={asset.id}>
                    {asset.label} ({asset.id})
                  </option>
                ))}
              </select>
            </div>
            <div className="grid grid-cols-3 gap-2">
              {(
                [
                  ['Theme', 'themeColor'],
                  ['Accent', 'accentColor'],
                  ['Launch', 'launchBackgroundColor'],
                ] as const
              ).map(([label, key]) => (
                <div key={key} className="space-y-1">
                  <Label>{label} color</Label>
                  <ProjectFieldInput
                    aria-label={`${label} color`}
                    aria-invalid={fieldInvalid(`/settings/app/${key}`)}
                    data-workbench-anchor={PROJECT_SETTINGS_FIELD_ANCHORS[`/settings/app/${key}`]}
                    value={settings.app[key] ?? ''}
                    tabId={tab.id}
                    saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                    path={`/settings/app/${key}`}
                    label={`Update ${label} color`}
                  />
                </div>
              ))}
            </div>
            <details className="space-y-2 text-xs">
              <summary className="cursor-pointer font-medium">
                Platform identifier overrides
              </summary>
              <div className="grid gap-2 pt-2">
                <Label htmlFor="android-app-id">Android application ID</Label>
                <ProjectFieldInput
                  id="android-app-id"
                  className="font-mono text-[11px]"
                  aria-invalid={fieldInvalid('/settings/app/android/applicationId')}
                  data-workbench-anchor={
                    PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/android/applicationId']
                  }
                  value={settings.app.android.applicationId ?? ''}
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/settings/app/android/applicationId"
                  label="Update Android application ID"
                />
                <Label htmlFor="apple-bundle-id">Apple bundle ID</Label>
                <ProjectFieldInput
                  id="apple-bundle-id"
                  className="font-mono text-[11px]"
                  aria-invalid={fieldInvalid('/settings/app/desktop/appleBundleId')}
                  data-workbench-anchor={
                    PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/desktop/appleBundleId']
                  }
                  value={settings.app.desktop.appleBundleId ?? ''}
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/settings/app/desktop/appleBundleId"
                  label="Update Apple bundle ID"
                />
                <Label htmlFor="linux-desktop-id">Linux desktop ID</Label>
                <ProjectFieldInput
                  id="linux-desktop-id"
                  className="font-mono text-[11px]"
                  aria-invalid={fieldInvalid('/settings/app/desktop/linuxDesktopId')}
                  data-workbench-anchor={
                    PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/desktop/linuxDesktopId']
                  }
                  value={settings.app.desktop.linuxDesktopId ?? ''}
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/settings/app/desktop/linuxDesktopId"
                  label="Update Linux desktop ID"
                />
                <Label htmlFor="windows-identity">Windows identity</Label>
                <ProjectFieldInput
                  id="windows-identity"
                  aria-invalid={fieldInvalid('/settings/app/desktop/windowsIdentity')}
                  data-workbench-anchor={
                    PROJECT_SETTINGS_FIELD_ANCHORS['/settings/app/desktop/windowsIdentity']
                  }
                  value={settings.app.desktop.windowsIdentity ?? ''}
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/settings/app/desktop/windowsIdentity"
                  label="Update Windows identity"
                />
              </div>
            </details>
          </CardContent>
        </Card>
      ) : null}

      {activeCategory === 'distribution-notices' ? (
        <Card data-workbench-anchor="projectSettings.distributionNotices">
          <ProjectFieldError field={distributionNoticesDraft} />
          <CardHeader>
            <CardTitle>{t('projectSettings.distributionNotices.title')}</CardTitle>
            <CardDescription>
              {t('projectSettings.distributionNotices.description')}
            </CardDescription>
          </CardHeader>
          <CardContent className="grid gap-3">
            {settings.distributionNotices.map((notice, index) => (
              <div
                key={`${notice.path}:${index}:${notice.displayName ?? ''}`}
                className="flex items-center gap-2"
              >
                <div className="min-w-0 flex-1">
                  <div className="break-all text-sm">{notice.path}</div>
                  <Input
                    aria-label={t('projectSettings.distributionNotices.displayNameFor', {
                      path: notice.path,
                    })}
                    placeholder={t('projectSettings.distributionNotices.displayName')}
                    defaultValue={notice.displayName ?? ''}
                    onBlur={(event) => {
                      const displayName = event.currentTarget.value.trim() || undefined;
                      if (displayName === notice.displayName) return;
                      void setDistributionNotices(
                        settings.distributionNotices.map((item, position) =>
                          position === index ? { ...item, displayName } : item,
                        ),
                      );
                    }}
                  />
                </div>
                <Button
                  type="button"
                  size="sm"
                  variant="outline"
                  onClick={() =>
                    setDistributionNotices(
                      settings.distributionNotices.filter((_, position) => position !== index),
                    )
                  }
                >
                  {t('projectSettings.distributionNotices.remove')}
                </Button>
              </div>
            ))}
            <div className="flex gap-2">
              <Input
                aria-label={t('projectSettings.distributionNotices.path')}
                placeholder="support/licenses/NOTICE.txt"
                disabled={noticeAddPending}
                value={noticePathDraft}
                onChange={(event) => setNoticePathDraft(event.currentTarget.value)}
              />
              <Button
                type="button"
                disabled={
                  noticeAddPending ||
                  !noticePathDraft.trim() ||
                  settings.distributionNotices.some(
                    (notice) => notice.path === noticePathDraft.trim(),
                  )
                }
                onClick={async () => {
                  if (noticeAddInFlight.current) return;
                  const initial = useProjectStore.getState();
                  const projectSessionId = initial.projectSessionId;
                  if (!projectSessionId) {
                    setNoticeValidationError(
                      t('projectSettings.distributionNotices.sessionMissing'),
                    );
                    return;
                  }
                  const instanceId = initial.projectInstanceId;
                  const relativePath = noticePathDraft.trim();
                  noticeAddInFlight.current = true;
                  setNoticeAddPending(true);
                  let inspected;
                  try {
                    inspected = await window.noveltea.inspectProjectAttachmentFile(
                      projectSessionId,
                      relativePath,
                    );
                  } catch (error) {
                    if (useProjectStore.getState().projectInstanceId === instanceId)
                      setNoticeValidationError(String(error));
                    return;
                  } finally {
                    noticeAddInFlight.current = false;
                    setNoticeAddPending(false);
                  }
                  const current = useProjectStore.getState();
                  if (
                    current.projectInstanceId !== instanceId ||
                    current.projectSessionId !== projectSessionId ||
                    !current.document
                  )
                    return;
                  const currentProject = projectForEditor(current.document);
                  if (!currentProject) return;
                  const notices = projectSettingsForEditing(currentProject).distributionNotices;
                  if (notices.some((notice) => notice.path === relativePath)) return;
                  if (!inspected.exists || inspected.noticeError) {
                    setNoticeValidationError(
                      inspected.noticeError ??
                        inspected.error ??
                        t('projectSettings.distributionNotices.invalid'),
                    );
                    return;
                  }
                  setNoticeValidationError(null);
                  if (await setDistributionNotices([...notices, { path: relativePath }]))
                    setNoticePathDraft('');
                }}
              >
                {t('projectSettings.distributionNotices.add')}
              </Button>
            </div>
            {noticeValidationError ? (
              <p role="alert" className="text-sm text-destructive">
                {noticeValidationError}
              </p>
            ) : null}
          </CardContent>
        </Card>
      ) : null}

      {activeCategory === 'integrations' ? (
        <Card
          id="project-settings-comfyui"
          data-workbench-anchor="projectSettings.comfyuiWorkflows"
        >
          <CardHeader>
            <CardTitle>{t('comfyuiWorkflows.title')}</CardTitle>
            <CardDescription>{t('comfyuiWorkflows.description')}</CardDescription>
          </CardHeader>
          <CardContent className="space-y-3">
            <div className="grid gap-2 text-xs">
              <div className="flex items-center justify-between gap-2 rounded border px-3 py-2">
                <span className="text-muted-foreground">
                  {t('comfyuiWorkflows.summary.active')}
                </span>
                <Badge variant="secondary">{workflowSummary.activeCount}</Badge>
              </div>
              <div className="flex items-center justify-between gap-2 rounded border px-3 py-2">
                <span className="text-muted-foreground">
                  {t('comfyuiWorkflows.summary.project')}
                </span>
                <Badge variant="outline">{workflowSummary.projectCount}</Badge>
              </div>
              <div className="flex items-center justify-between gap-2 rounded border px-3 py-2">
                <span className="text-muted-foreground">
                  {t('comfyuiWorkflows.summary.invalidProject')}
                </span>
                <Badge
                  variant={workflowSummary.invalidProjectCount > 0 ? 'destructive' : 'outline'}
                >
                  {workflowSummary.invalidProjectCount}
                </Badge>
              </div>
              {workflowSummaryMessage ? (
                <div className="rounded border p-2 text-muted-foreground">
                  {workflowSummaryMessage}
                </div>
              ) : null}
              <Button size="sm" variant="outline" onClick={openWorkflowManager}>
                {t('comfyuiWorkflows.actions.manage')}
              </Button>
            </div>
          </CardContent>
        </Card>
      ) : null}

      {activeCategory === 'transitions' ? (
        <Card data-workbench-anchor="projectSettings.roomNavigationTransition">
          <CardHeader>
            <CardTitle>Room navigation transition</CardTitle>
            <CardDescription>
              Project fallback used when neither a request nor the selected exit supplies a
              transition.
            </CardDescription>
          </CardHeader>
          <CardContent className="grid gap-3 @3xl:grid-cols-2">
            <div className="space-y-1">
              <Label htmlFor="transition-kind">Kind</Label>
              <select
                id="transition-kind"
                className="h-8 w-full rounded-md border border-input bg-background px-2 text-xs"
                aria-invalid={fieldInvalid('/settings/presentation/roomNavigationTransition/kind')}
                data-workbench-anchor={
                  PROJECT_SETTINGS_FIELD_ANCHORS[
                    '/settings/presentation/roomNavigationTransition/kind'
                  ]
                }
                value={settings.presentation.roomNavigationTransition.kind}
                onChange={(event) =>
                  setRoomNavigationTransitionKind(
                    event.currentTarget
                      .value as typeof settings.presentation.roomNavigationTransition.kind,
                  )
                }
              >
                <option value="cut">cut</option>
                <option value="fade">fade</option>
                <option value="dissolve">dissolve</option>
                <option value="material">{t('roomNavigation.material')}</option>
                <option value="camera-blend">{t('roomNavigation.camera-blend')}</option>
                <option value="camera-track">{t('roomNavigation.camera-track')}</option>
              </select>
            </div>
            {settings.presentation.roomNavigationTransition.kind !== 'cut' ? (
              <div className="space-y-1">
                <Label htmlFor="transition-duration">Duration (ms)</Label>
                <ProjectFieldNumber
                  id="transition-duration"
                  tabId={tab.id}
                  saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                  path="/settings/presentation/roomNavigationTransition/durationMs"
                  label="Update room navigation transition duration"
                  mode="integer"
                  min={0}
                  value={settings.presentation.roomNavigationTransition.durationMs}
                  aria-invalid={fieldInvalid(
                    '/settings/presentation/roomNavigationTransition/durationMs',
                  )}
                />
              </div>
            ) : null}
            {settings.presentation.roomNavigationTransition.kind === 'fade' ? (
              <div
                className="space-y-1"
                data-workbench-anchor={
                  PROJECT_SETTINGS_FIELD_ANCHORS[
                    '/settings/presentation/roomNavigationTransition/color'
                  ]
                }
              >
                <Label>Fade color</Label>
                <ProjectTransitionColorField
                  tabId={tab.id}
                  value={settings.presentation.roomNavigationTransition.color}
                />
              </div>
            ) : null}
            {project && (
              <RoomNavigationPolicyFields
                project={project}
                transition={settings.presentation.roomNavigationTransition}
                onChange={setRoomNavigationTransition}
              />
            )}
            <label className="flex items-center gap-2">
              <ProjectFieldSwitch
                tabId={tab.id}
                saveUnitId={PROJECT_SETTINGS_SAVE_UNIT_ID}
                path="/settings/presentation/roomNavigationTransition/skippable"
                label="Update room navigation transition skip policy"
                value={settings.presentation.roomNavigationTransition.skippable}
              />
              Skippable
            </label>
          </CardContent>
        </Card>
      ) : null}

      {activeCategory === 'status' ? (
        <>
          <Card data-workbench-anchor="projectSettings.exportReadiness">
            <CardHeader>
              <CardTitle>Export Readiness</CardTitle>
              <CardDescription>
                Package export currently requires a room entrypoint.
              </CardDescription>
            </CardHeader>
            <CardContent className="space-y-2 text-xs">
              <div className="flex items-center gap-2">
                <Badge variant={entrypointIsRoom ? 'default' : 'destructive'}>
                  {entrypointIsRoom ? 'ready' : 'missing'}
                </Badge>
                <span>
                  {entrypointIsRoom
                    ? `Entrypoint room: ${entrypointIsRoom}`
                    : 'Choose an entrypoint room before exporting.'}
                </span>
              </div>
              <div className="flex items-center gap-2">
                <Badge variant="secondary">built-in fallback</Badge>
                <span>System layouts and font can use built-in resources.</span>
              </div>
            </CardContent>
          </Card>

          <Card data-workbench-anchor="projectSettings.diagnostics">
            <CardHeader>
              <CardTitle>Diagnostics</CardTitle>
              <CardDescription>
                Project-level validation relevant to settings and export.
              </CardDescription>
            </CardHeader>
            <CardContent className="space-y-2 text-xs">
              <DiagnosticList
                items={relevantDiagnosticItems}
                emptyMessage="No project settings diagnostics."
              />
            </CardContent>
          </Card>
        </>
      ) : null}
      <SearchSelectorDialog
        open={entrypointSelectorOpen}
        title={t('selectors.entrypoint.title')}
        placeholder={t('selectors.entrypoint.placeholder')}
        emptyMessage={t('selectors.entrypoint.empty')}
        items={entrypointItems}
        selectedId={
          project.entrypoint ? `record:${project.entrypoint.kind}s:${project.entrypoint.id}` : null
        }
        onSelect={(item) => {
          if (!item.collection || !item.entityId) return;
          if (
            item.collection === 'rooms' ||
            item.collection === 'scenes' ||
            item.collection === 'dialogues'
          ) {
            void setEntrypoint({
              kind: item.collection.slice(0, -1) as 'room' | 'scene' | 'dialogue',
              id: item.entityId,
            });
          }
        }}
        onOpenChange={setEntrypointSelectorOpen}
      />
      <SearchSelectorDialog
        open={bootstrapModuleSelectorOpen}
        title="Choose Bootstrap Module"
        placeholder="Search Script Modules..."
        emptyMessage="No Script Modules found."
        items={scriptItems}
        selectedId={`record:scripts:${project.bootstrapModule.$ref.id}`}
        onSelect={(item) => {
          if (item.collection !== 'scripts' || !item.entityId) return;
          void runProjectCommand(
            'project.setBootstrapModule',
            { scriptId: item.entityId },
            'Set Bootstrap Module',
          );
        }}
        onOpenChange={setBootstrapModuleSelectorOpen}
      />
      <SearchSelectorDialog
        open={!!systemLayoutSelectorRole}
        title={
          systemLayoutSelectorRole
            ? `Choose ${systemLayoutRoleLabels[systemLayoutSelectorRole]}`
            : 'Choose system layout'
        }
        placeholder="Search layouts..."
        emptyMessage="No compatible layouts found. System layouts require an empty Mount Contract."
        items={layoutItems}
        selectedId={
          systemLayoutSelectorRole
            ? systemLayoutSelectedId(
                systemLayoutSelectorRole,
                getSystemLayoutSetting(project, systemLayoutSelectorRole)?.$ref.id,
              )
            : null
        }
        onSelect={(item) => {
          if (!systemLayoutSelectorRole || !item.entityId) return;
          void setSystemLayout(systemLayoutSelectorRole, item.entityId);
        }}
        onOpenChange={(open) => setSystemLayoutSelectorRole(open ? systemLayoutSelectorRole : null)}
      />
      <Dialog
        open={pendingCursorForceDeleteId !== null}
        onOpenChange={(open) => {
          if (!open) setPendingCursorForceDeleteId(null);
        }}
      >
        <DialogPopup>
          <DialogTitle>{t('projectSettings.cursors.forceDeleteTitle')}</DialogTitle>
          <DialogDescription>
            {t('projectSettings.cursors.forceDeleteDescription')}
          </DialogDescription>
          <DialogFooter>
            <Button
              type="button"
              variant="outline"
              onClick={() => setPendingCursorForceDeleteId(null)}
            >
              {t('projectSettings.cursors.cancel')}
            </Button>
            <Button
              type="button"
              variant="destructive"
              onClick={() => {
                if (!pendingCursorForceDeleteId) return;
                const index = currentSettings.cursors.named.findIndex(
                  (cursor) => cursor.id === pendingCursorForceDeleteId,
                );
                if (index >= 0) void removeNamedCursor(index, true);
              }}
            >
              {t('projectSettings.cursors.forceDelete')}
            </Button>
          </DialogFooter>
        </DialogPopup>
      </Dialog>
      <Dialog open={resolutionDialogOpen} onOpenChange={setResolutionDialogOpen}>
        <DialogPopup>
          <DialogTitle>Change Reference Resolution</DialogTitle>
          <DialogDescription>
            This changes the project-wide authored world canvas. Existing source assets are not
            rewritten. Confirm both integer dimensions from 1 through{' '}
            {MAX_REFERENCE_RESOLUTION_DIMENSION.toLocaleString()} to apply one undoable settings
            command.
          </DialogDescription>
          <div className="grid grid-cols-2 gap-3">
            <div className="space-y-1">
              <Label htmlFor="reference-resolution-width">Width</Label>
              <Input
                id="reference-resolution-width"
                autoFocus
                inputMode="numeric"
                value={resolutionWidth}
                aria-invalid={resolutionWidth.length > 0 && !/^\d+$/.test(resolutionWidth)}
                onChange={(event) => setResolutionWidth(event.currentTarget.value)}
              />
            </div>
            <div className="space-y-1">
              <Label htmlFor="reference-resolution-height">Height</Label>
              <Input
                id="reference-resolution-height"
                inputMode="numeric"
                value={resolutionHeight}
                aria-invalid={resolutionHeight.length > 0 && !/^\d+$/.test(resolutionHeight)}
                onChange={(event) => setResolutionHeight(event.currentTarget.value)}
              />
            </div>
          </div>
          {!resolutionDialogValid ? (
            <p className="text-xs text-destructive">
              Width and height must both be integers from 1 through{' '}
              {MAX_REFERENCE_RESOLUTION_DIMENSION.toLocaleString()}.
            </p>
          ) : null}
          <DialogFooter>
            <Button type="button" variant="outline" onClick={() => setResolutionDialogOpen(false)}>
              Cancel
            </Button>
            <Button
              type="button"
              disabled={!resolutionDialogValid}
              onClick={async () => {
                if (
                  resolutionDialogValid &&
                  (await setReferenceResolution(parsedResolutionWidth, parsedResolutionHeight))
                )
                  setResolutionDialogOpen(false);
              }}
            >
              Confirm Resolution Change
            </Button>
          </DialogFooter>
        </DialogPopup>
      </Dialog>
    </CategorizedEditorLayout>
  );
}
