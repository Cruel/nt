import {
  ChevronDown,
  Crosshair,
  Eye,
  Focus,
  Grid3X3,
  HelpCircle,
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
  isStageViewportSnapConfig,
  type StageViewportEditConfig,
  type StageViewportSnapConfig,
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
