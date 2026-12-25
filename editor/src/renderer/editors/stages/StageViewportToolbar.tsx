import {
  ChevronDown,
  Crosshair,
  Eye,
  Focus,
  Grid3X3,
  HelpCircle,
  Layers,
  Magnet,
  Maximize,
  MousePointer2,
  Move,
  PanelLeft,
  PanelRight,
  RotateCw,
  Scaling,
} from 'lucide-react';
import { useTranslation } from 'react-i18next';
import { Popover, PopoverContent, PopoverTrigger } from '@/components/ui/popover';
import { useCommandHotkeyLabels } from '@/hotkeys/use-command-hotkey-label';
import type { ViewportHotkeyId } from '../../../shared/editor-hotkeys';
import { ScrubNumberField } from './inspector/ScrubNumberField';
import {
  defaultStageViewportInspectionOptions,
  isStageViewportInspectionActive,
  isStageViewportSnapConfig,
  type StageViewportEditConfig,
  type StageViewportInspectionMode,
  type StageViewportInspectionOptions,
  type StageViewportInspectionSnapshot,
  type StageViewportSnapConfig,
  type StageViewportWeightChannel,
} from '../../../shared/preview-protocol';

type ViewportTool = NonNullable<StageViewportEditConfig['tool']>;
type ViewportAxis = NonNullable<StageViewportEditConfig['axis']>;
type ViewportOrientation = NonNullable<StageViewportEditConfig['orientation']>;

const TOOL_ICONS = {
  select: MousePointer2,
  move: Move,
  rotate: RotateCw,
  scale: Scaling,
  pivot: Crosshair,
} as const;

const TOOL_HOTKEY_IDS: Record<ViewportTool, ViewportHotkeyId> = {
  select: 'viewport.select',
  move: 'viewport.move',
  rotate: 'viewport.rotate',
  scale: 'viewport.scale',
  pivot: 'viewport.pivot',
};

function withShortcutHint(label: string, shortcut: string | null): string {
  return shortcut ? `${label} (${shortcut})` : label;
}

const iconButtonClass =
  'inline-flex items-center justify-center rounded p-1.5 text-muted-foreground transition-colors hover:bg-muted hover:text-foreground disabled:pointer-events-none disabled:opacity-40 aria-pressed:bg-accent aria-pressed:text-accent-foreground';

const selectClass =
  'h-7 rounded border border-input bg-background px-1.5 text-xs text-foreground disabled:opacity-50';

const INSPECTION_MODES: ReadonlyArray<{
  value: StageViewportInspectionMode;
  label: string;
}> = [
  { value: 'final', label: 'Final output' },
  { value: 'solo-r', label: 'Solo R' },
  { value: 'solo-g', label: 'Solo G' },
  { value: 'solo-b', label: 'Solo B' },
  { value: 'solo-a', label: 'Solo A' },
  { value: 'visual-mask', label: 'Visual Mask coverage' },
  { value: 'deformation-weights', label: 'Deformation weights' },
  { value: 'unclipped', label: 'Unclipped content' },
  { value: 'compositing-bypass', label: 'Compositing bypass' },
];

const WEIGHT_CHANNELS: ReadonlyArray<{
  value: StageViewportWeightChannel;
  label: string;
}> = [
  { value: 'all', label: 'All' },
  { value: 'r', label: 'R' },
  { value: 'g', label: 'G' },
  { value: 'b', label: 'B' },
  { value: 'a', label: 'A' },
];

function formatBytes(bytes: number): string {
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(1)} MiB`;
  if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KiB`;
  return `${bytes} B`;
}

function ToolbarDivider() {
  return <div aria-hidden="true" className="mx-1 h-4 w-px shrink-0 bg-border" />;
}

export function StageViewportToolbar({
  edit,
  onTogglePreview,
  extraControls,
  status,
  space,
  treeCollapsed,
  inspectorCollapsed,
  onToggleTree,
  onToggleInspector,
  showGrid,
  onToggleGrid,
  viewportTool,
  rawPivotEligible,
  pivotEnabled,
  pivotEligible,
  canvasGroup,
  multiple,
  selectedHandleDimensions,
  orientation,
  onSelectTool,
  onChangeOrientation,
  onTogglePivotEdit,
  axis,
  onChangeAxis,
  snap,
  onToggleSnap,
  onChangeSnap,
  onFrame,
  onResetView,
  inspection = defaultStageViewportInspectionOptions(),
  inspectionSnapshot = null,
  onChangeInspection,
  onResetInspection,
}: {
  edit: boolean;
  onTogglePreview: () => void;
  extraControls: React.ReactNode;
  status?: React.ReactNode;
  space: 'canvas-2d' | 'world-3d';
  treeCollapsed: boolean;
  inspectorCollapsed: boolean;
  onToggleTree: () => void;
  onToggleInspector: () => void;
  showGrid: boolean;
  onToggleGrid: () => void;
  viewportTool: ViewportTool;
  rawPivotEligible: boolean;
  pivotEnabled: boolean;
  pivotEligible: boolean;
  canvasGroup: boolean;
  multiple: boolean;
  selectedHandleDimensions?: number;
  orientation: ViewportOrientation;
  onSelectTool: (tool: ViewportTool) => void;
  onChangeOrientation: (orientation: ViewportOrientation) => void;
  onTogglePivotEdit: () => void;
  axis: ViewportAxis;
  onChangeAxis: (axis: ViewportAxis) => void;
  snap: StageViewportSnapConfig;
  onToggleSnap: () => void;
  onChangeSnap: (next: StageViewportSnapConfig) => void;
  onFrame: () => void;
  onResetView: () => void;
  inspection?: StageViewportInspectionOptions;
  inspectionSnapshot?: StageViewportInspectionSnapshot | null;
  onChangeInspection?: (next: StageViewportInspectionOptions) => void;
  onResetInspection?: () => void;
}) {
  const { t } = useTranslation('workspace');
  const formatCommandHotkey = useCommandHotkeyLabels();

  const toolShortcutLabels = (
    ['viewport.select', 'viewport.move', 'viewport.rotate', 'viewport.scale'] as const
  )
    .map((id) => formatCommandHotkey(id))
    .filter((label): label is string => label !== null);
  const orientationShortcut = formatCommandHotkey('viewport.orientation');
  const frameShortcut = formatCommandHotkey('viewport.frame');
  const pivotShortcut = formatCommandHotkey('viewport.pivot');
  const cancelShortcut = formatCommandHotkey('viewport.cancel');
  const cameraPreviewShortcut = formatCommandHotkey('viewport.toggleCameraPreview');

  const shortcuts: Array<[string, string]> = [
    ...(toolShortcutLabels.length > 0
      ? ([[toolShortcutLabels.join(' / '), 'Tools']] as Array<[string, string]>)
      : []),
    ...(orientationShortcut
      ? ([[orientationShortcut, 'Orientation (World / Local)']] as Array<[string, string]>)
      : []),
    ...(frameShortcut ? ([[frameShortcut, 'Frame selection']] as Array<[string, string]>) : []),
    ...(cameraPreviewShortcut
      ? ([[cameraPreviewShortcut, 'Toggle camera preview']] as Array<[string, string]>)
      : []),
    ...(cancelShortcut
      ? ([[cancelShortcut, 'Cancel drag / clear selection']] as Array<[string, string]>)
      : []),
    ['Middle-drag', 'Pan'],
    ['Wheel', 'Zoom'],
    ...(space === 'canvas-2d'
      ? ([
          ...(pivotShortcut ? ([[pivotShortcut, 'Pivot Edit']] as Array<[string, string]>) : []),
          ['Shift+click', 'Toggle selection'],
          ['Shift+drag', 'Constrain'],
          ['Alt+resize', 'Symmetric resize'],
          ['Drag empty', 'Marquee select'],
          ['Space+drag', 'Pan'],
        ] as Array<[string, string]>)
      : ([
          ['Alt+click', 'Model Node'],
          ...(pivotShortcut ? ([[pivotShortcut, 'Pivot']] as Array<[string, string]>) : []),
          ['Right-drag', 'Orbit'],
          ['Shift+right-drag', 'Look'],
          ['RMB + WASD / QE', 'Fly camera'],
        ] as Array<[string, string]>)),
  ];

  return (
    <div className="flex flex-wrap items-center gap-0.5 border-b bg-muted/20 px-2 py-1 text-xs">
      <button
        type="button"
        aria-label={t('stageShell.toggleTree')}
        aria-pressed={!treeCollapsed}
        title={t('stageShell.toggleTree')}
        className={iconButtonClass}
        onClick={onToggleTree}
      >
        <PanelLeft className="size-3.5" />
      </button>

      <button
        type="button"
        aria-label={t('stageShell.preview')}
        title={t('stageShell.preview')}
        aria-pressed={!edit}
        className={iconButtonClass}
        onClick={onTogglePreview}
      >
        <Eye className="size-3.5" />
      </button>
      {extraControls}
      {edit && (
        <>
          <ToolbarDivider />
          <div className="flex items-center gap-0.5" role="group" aria-label="Transform tools">
            {(['select', 'move', 'rotate', 'scale', 'pivot'] as const)
              .filter((value) => value !== 'pivot' || rawPivotEligible)
              .map((value) => {
                const label =
                  space === 'world-3d' && value === 'select' ? t('worldViewport.transform') : value;
                const displayLabel = label.charAt(0).toUpperCase() + label.slice(1);
                const disabled =
                  (canvasGroup && value !== 'move') || (multiple && value === 'pivot');
                const title =
                  canvasGroup && value !== 'move'
                    ? t('worldViewport.groupMoveOnly')
                    : multiple && value === 'pivot'
                      ? t('worldViewport.groupPivotUnavailable')
                      : withShortcutHint(displayLabel, formatCommandHotkey(TOOL_HOTKEY_IDS[value]));
                const Icon = TOOL_ICONS[value];
                return (
                  <button
                    key={value}
                    type="button"
                    aria-label={label}
                    disabled={disabled}
                    title={title}
                    aria-pressed={!pivotEnabled && viewportTool === value}
                    onClick={() => onSelectTool(value)}
                    className={iconButtonClass}
                  >
                    <Icon className="size-3.5" />
                  </button>
                );
              })}
            {space === 'canvas-2d' && (
              <button
                type="button"
                aria-pressed={pivotEnabled}
                disabled={!pivotEligible}
                title={withShortcutHint('Pivot Edit', pivotShortcut)}
                onClick={onTogglePivotEdit}
                className="ml-0.5 rounded px-2 py-1 text-xs text-muted-foreground transition-colors hover:bg-muted hover:text-foreground disabled:pointer-events-none disabled:opacity-40 aria-pressed:bg-accent aria-pressed:text-accent-foreground"
              >
                Pivot Edit
              </button>
            )}
          </div>

          <ToolbarDivider />
          <div className="flex items-center gap-1">
            <select
              aria-label="Manipulation orientation"
              title={withShortcutHint('Manipulation orientation', orientationShortcut)}
              disabled={canvasGroup}
              value={canvasGroup ? 'world' : orientation}
              onChange={(event) => onChangeOrientation(event.target.value as ViewportOrientation)}
              className={selectClass}
            >
              <option value="world">World</option>
              <option value="local">Local</option>
            </select>
            <select
              aria-label="Manipulation axis"
              disabled={multiple}
              value={multiple ? 'free' : axis}
              onChange={(event) => onChangeAxis(event.target.value as ViewportAxis)}
              className={selectClass}
            >
              <option value="free">{viewportTool === 'rotate' ? 'Z' : 'Free'}</option>
              {(['x', 'y', 'z'] as const)
                .filter((value) =>
                  space === 'world-3d'
                    ? selectedHandleDimensions !== 2 || value !== 'z'
                    : viewportTool === 'rotate'
                      ? value === 'z'
                      : value !== 'z',
                )
                .map((value) => (
                  <option key={value} value={value}>
                    {value.toUpperCase()}
                  </option>
                ))}
            </select>
          </div>

          <ToolbarDivider />
          <div className="flex items-center gap-0.5">
            <button
              type="button"
              aria-label="Snap"
              title="Snap"
              aria-pressed={snap.enabled}
              className={iconButtonClass}
              onClick={onToggleSnap}
            >
              <Magnet className="size-3.5" />
            </button>
            <Popover>
              <PopoverTrigger
                aria-label={t('stageShell.snapSettings')}
                title={t('stageShell.snapSettings')}
                className="inline-flex h-6 items-center justify-center rounded px-1 text-muted-foreground transition-colors hover:bg-muted hover:text-foreground"
              >
                <ChevronDown className="size-3" />
              </PopoverTrigger>
              <PopoverContent side="bottom" align="start" className="w-56 space-y-2 p-3 text-xs">
                <div className="font-medium text-foreground">{t('stageShell.snapSettings')}</div>
                {(
                  [
                    [
                      'moveStep',
                      t('stageShell.snapMove'),
                      'Move snap step',
                      space === 'canvas-2d' ? 1 : 0.05,
                    ],
                    ['rotateStepDeg', t('stageShell.snapRotate'), 'Rotate snap step (degrees)', 1],
                    ['scaleStep', t('stageShell.snapScale'), 'Scale snap step', 0.05],
                  ] as const
                ).map(([field, visibleLabel, ariaLabel, step]) => (
                  <ScrubNumberField
                    key={field}
                    label={visibleLabel}
                    ariaLabel={ariaLabel}
                    value={snap[field]}
                    min={0.001}
                    step={step}
                    liveCommitDebounceMs={0}
                    onCommit={(value) => {
                      const next = { ...snap, [field]: value };
                      if (isStageViewportSnapConfig(next)) onChangeSnap(next);
                    }}
                  />
                ))}
              </PopoverContent>
            </Popover>
          </div>

          <ToolbarDivider />
          <div className="flex items-center gap-0.5">
            {space === 'world-3d' && (
              <button
                type="button"
                aria-label="XZ Grid"
                title="XZ Grid"
                aria-pressed={showGrid}
                onClick={onToggleGrid}
                className={iconButtonClass}
              >
                <Grid3X3 className="size-3.5" />
              </button>
            )}
            <button
              type="button"
              className={iconButtonClass}
              aria-label="Frame"
              title={withShortcutHint('Frame selection', frameShortcut)}
              onClick={onFrame}
            >
              <Focus className="size-3.5" />
            </button>
            <button
              type="button"
              className={iconButtonClass}
              aria-label="Reset view"
              title={space === 'canvas-2d' ? 'Fit reference canvas' : 'Reset workspace camera'}
              onClick={onResetView}
            >
              <Maximize className="size-3.5" />
            </button>
          </div>

          {onChangeInspection && (
            <>
              <ToolbarDivider />
              <Popover>
                <PopoverTrigger
                  aria-label="Viewport inspection"
                  title="Viewport inspection (selection-scoped diagnostics)"
                  aria-pressed={isStageViewportInspectionActive(inspection)}
                  className="inline-flex items-center gap-1 rounded px-1.5 py-1 text-xs text-muted-foreground transition-colors hover:bg-muted hover:text-foreground aria-pressed:bg-accent aria-pressed:text-accent-foreground"
                >
                  <Layers className="size-3.5" />
                  <span>Inspect</span>
                  {isStageViewportInspectionActive(inspection) && (
                    <span
                      aria-hidden="true"
                      className="size-1.5 rounded-full bg-amber-500"
                    />
                  )}
                  <ChevronDown className="size-3" />
                </PopoverTrigger>
                <PopoverContent
                  side="bottom"
                  align="start"
                  className="w-80 space-y-3 p-3 text-xs"
                >
                  <div className="flex items-center justify-between">
                    <span className="font-medium text-foreground">Viewport Inspection</span>
                    {isStageViewportInspectionActive(inspection) && onResetInspection && (
                      <button
                        type="button"
                        className="rounded px-1.5 py-0.5 text-[11px] text-muted-foreground hover:bg-muted hover:text-foreground"
                        onClick={onResetInspection}
                      >
                        Reset
                      </button>
                    )}
                  </div>

                  <div className="space-y-1.5">
                    <div className="text-[11px] font-medium text-muted-foreground">
                      Selection View Mode
                    </div>
                    <div
                      className="grid grid-cols-2 gap-1"
                      role="radiogroup"
                      aria-label="Selection inspection view mode"
                    >
                      {INSPECTION_MODES.map((entry) => (
                        <button
                          key={entry.value}
                          type="button"
                          role="radio"
                          aria-checked={inspection.mode === entry.value}
                          onClick={() =>
                            onChangeInspection({ ...inspection, mode: entry.value })
                          }
                          className={`rounded border px-2 py-1 text-left text-[11px] transition-colors ${
                            inspection.mode === entry.value
                              ? 'border-accent bg-accent text-accent-foreground'
                              : 'border-border bg-background text-muted-foreground hover:bg-muted hover:text-foreground'
                          }`}
                        >
                          {entry.label}
                        </button>
                      ))}
                    </div>
                  </div>

                  {inspection.mode === 'deformation-weights' && (
                    <div className="space-y-1">
                      <div className="text-[11px] font-medium text-muted-foreground">
                        Weight Channel
                      </div>
                      <div
                        className="flex items-center gap-1"
                        role="radiogroup"
                        aria-label="Deformation weight channel"
                      >
                        {WEIGHT_CHANNELS.map((channel) => (
                          <button
                            key={channel.value}
                            type="button"
                            role="radio"
                            aria-checked={inspection.weightChannel === channel.value}
                            onClick={() =>
                              onChangeInspection({
                                ...inspection,
                                weightChannel: channel.value,
                              })
                            }
                            className={`flex-1 rounded border px-1.5 py-0.5 text-center text-[11px] ${
                              inspection.weightChannel === channel.value
                                ? 'border-accent bg-accent text-accent-foreground'
                                : 'border-border bg-background text-muted-foreground hover:bg-muted'
                            }`}
                          >
                            {channel.label}
                          </button>
                        ))}
                      </div>
                    </div>
                  )}

                  <div className="space-y-1.5 border-t pt-2">
                    <div className="text-[11px] font-medium text-muted-foreground">
                      Diagnostic Overlays
                    </div>
                    {(
                      [
                        ['showNeutralGrid', 'Neutral grid wireframe'],
                        ['showDisplacedGrid', 'Displaced grid wireframe'],
                        ['showConservativeBounds', 'Conservative bounds'],
                        ['showRenderSurfacePreview', 'Render Surface previews'],
                      ] as const
                    ).map(([field, label]) => (
                      <label
                        key={field}
                        className="flex cursor-pointer items-center gap-2 text-[11px] text-foreground"
                      >
                        <input
                          type="checkbox"
                          checked={inspection[field]}
                          onChange={(event) =>
                            onChangeInspection({
                              ...inspection,
                              [field]: event.currentTarget.checked,
                            })
                          }
                        />
                        <span>{label}</span>
                      </label>
                    ))}
                  </div>

                  {inspectionSnapshot && (
                    <div className="space-y-1.5 border-t pt-2">
                      <div className="text-[11px] font-medium text-muted-foreground">
                        Native Resource Costs
                      </div>
                      <dl className="grid grid-cols-2 gap-x-2 gap-y-0.5 text-[11px]">
                        <dt className="text-muted-foreground">Surface pool</dt>
                        <dd className="text-right font-mono">
                          {inspectionSnapshot.surfacePoolUsed} /{' '}
                          {inspectionSnapshot.surfacePoolCapacity}
                        </dd>
                        <dt className="text-muted-foreground">Producers</dt>
                        <dd className="text-right font-mono">
                          {inspectionSnapshot.producerUsed} /{' '}
                          {inspectionSnapshot.producerCapacity}
                        </dd>
                        <dt className="text-muted-foreground">Producer views</dt>
                        <dd className="text-right font-mono">
                          {inspectionSnapshot.viewUsed} / {inspectionSnapshot.viewCapacity}
                        </dd>
                        <dt className="text-muted-foreground">Effect memory</dt>
                        <dd className="text-right font-mono">
                          {formatBytes(inspectionSnapshot.effectWorkingSetBytes)} /{' '}
                          {formatBytes(inspectionSnapshot.effectWorkingSetCapacityBytes)}
                        </dd>
                        <dt className="text-muted-foreground">Flattened / Blurred</dt>
                        <dd className="text-right font-mono">
                          {inspectionSnapshot.flattenedGroups} (d
                          {inspectionSnapshot.maxFlattenDepth}) /{' '}
                          {inspectionSnapshot.blurredGroups}
                        </dd>
                        {inspectionSnapshot.hasGrid && (
                          <>
                            <dt className="text-muted-foreground">Selected grid</dt>
                            <dd className="text-right font-mono">
                              {inspectionSnapshot.gridCols}×{inspectionSnapshot.gridRows}
                            </dd>
                          </>
                        )}
                      </dl>

                      {inspectionSnapshot.surfaces.length > 0 && (
                        <div className="space-y-0.5 pt-1">
                          <div className="text-[10px] font-medium uppercase tracking-wide text-muted-foreground">
                            Committed Surfaces
                          </div>
                          <ul className="max-h-24 space-y-0.5 overflow-y-auto font-mono text-[10px] text-muted-foreground">
                            {inspectionSnapshot.surfaces.map((surface, index) => (
                              <li
                                key={`${surface.kind}-${surface.label}-${index}`}
                                className="flex items-center justify-between gap-2"
                              >
                                <span className="truncate">
                                  [{surface.kind}] {surface.label}
                                </span>
                                <span className="shrink-0">
                                  {surface.width}×{surface.height} ({formatBytes(surface.bytes)})
                                </span>
                              </li>
                            ))}
                          </ul>
                        </div>
                      )}

                      {inspectionSnapshot.diagnostics.length > 0 && (
                        <div
                          role="status"
                          className={`rounded border p-1.5 text-[11px] ${
                            inspectionSnapshot.missingContext
                              ? 'border-amber-500/40 bg-amber-500/10 text-amber-200'
                              : 'border-border bg-muted/40 text-muted-foreground'
                          }`}
                        >
                          {inspectionSnapshot.diagnostics.map((message, index) => (
                            <div key={index}>{message}</div>
                          ))}
                        </div>
                      )}
                    </div>
                  )}
                </PopoverContent>
              </Popover>
            </>
          )}
        </>
      )}

      <div className="ml-auto flex items-center gap-0.5">
        {status}
        {edit && (
          <Popover>
            <PopoverTrigger
              aria-label={t('stageShell.shortcuts')}
              title={t('stageShell.shortcuts')}
              className={iconButtonClass}
            >
              <HelpCircle className="size-3.5" />
            </PopoverTrigger>
            <PopoverContent side="bottom" align="end" className="w-72 space-y-2 p-3 text-xs">
              <div className="font-medium text-foreground">{t('stageShell.shortcuts')}</div>
              <dl className="grid grid-cols-[auto_1fr] gap-x-3 gap-y-1.5">
                {shortcuts.map(([keys, description]) => (
                  <div key={keys} className="contents">
                    <dt>
                      <kbd className="rounded border bg-muted px-1.5 py-0.5 font-mono text-[11px] text-foreground">
                        {keys}
                      </kbd>
                    </dt>
                    <dd className="self-center text-muted-foreground">{description}</dd>
                  </div>
                ))}
              </dl>
              {multiple && (
                <p className="border-t pt-2 text-[11px] text-muted-foreground">
                  {t(
                    canvasGroup
                      ? 'worldViewport.groupMoveOnly'
                      : 'worldViewport.groupTransformHint',
                  )}
                </p>
              )}
            </PopoverContent>
          </Popover>
        )}
        <button
          type="button"
          aria-label={t('stageShell.toggleInspector')}
          aria-pressed={!inspectorCollapsed}
          title={t('stageShell.toggleInspector')}
          className={iconButtonClass}
          onClick={onToggleInspector}
        >
          <PanelRight className="size-3.5" />
        </button>
      </div>
    </div>
  );
}
