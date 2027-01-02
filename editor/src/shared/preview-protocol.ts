import { z } from 'zod';
import { revealTimingMarkerSchema, visemeKeyframeSchema } from './project-schema/authoring-speech';
import {
  previewPlayerHandleSchema,
  previewPlayerOperationSchema,
  previewPlayerNativeResponseSchema,
  type PreviewPlayerHandle,
  type PreviewPlayerOperation,
  type PreviewPlayerNativeResponse,
} from './preview-player-protocol';
import {
  isCameraPreviewPlacement,
  type CameraPreviewPlacement,
} from './camera-preview-preferences';
import type { PreviewWheelPolicy } from './preview-wheel-routing';
import {
  DEFAULT_PLAY_VIDEO_READINESS_MODE,
  appliedPreviewDocumentResultSchema,
  buildPlaceholderVideoTiming,
  focusedRecordPreviewDocumentSchema,
  focusedSimulationCommandSchema,
  focusedSimulationStateSchema,
  type FocusedSimulationCommand,
  type FocusedSimulationState,
  placeholderVideoTimingSchema,
  playVideoReadinessModeSchema,
  stageTransformDeltaSchema,
  stageTransientClearSchema,
  stageTransientPatchSchema,
  type AppliedPreviewDocumentResult,
  type FocusedRecordPreviewDocument,
  type PlaceholderVideoBuildResult,
  type PlaceholderVideoTiming,
  type PlayVideoReadinessMode,
  type StageTransformDelta,
  type StageTransientClear,
  type StageTransientPatch,
} from './focused-preview-contracts';

export {
  DEFAULT_PLAY_VIDEO_READINESS_MODE,
  buildPlaceholderVideoTiming,
  placeholderVideoTimingSchema,
  playVideoReadinessModeSchema,
  type PlaceholderVideoBuildResult,
  type PlaceholderVideoTiming,
  type PlayVideoReadinessMode,
};
import { shaderVariantSchema, type ShaderVariant } from './shader-variants';
import { compiledCompositionSchemas } from './project-schema/authoring-composition-contract';
import type { StageNodeWire } from './project-schema/compiled-project';
import {
  entityIdPattern,
  entityIdSchema,
  layoutContractIdPattern,
} from './project-schema/authoring-common';
import {
  isAssetProfilerWirePayload,
  isCanonicalUnsignedDecimal,
  type AssetProfilerWirePayload,
} from './asset-profiler-protocol';
import { parseHotkey, type HotkeyPlatform } from '@tanstack/hotkeys';
import {
  VIEWPORT_HOTKEY_IDS,
  resolveEffectiveEditorHotkeys,
  type EditorHotkeyOverrides,
  type PreviewShortcutFrameMode,
  type ViewportHotkeyId,
} from './editor-hotkeys';

export const PREVIEW_PROTOCOL_VERSION = 1;
export type FocusedControllerAction = 'play' | 'pause' | 'reset';
export type FocusedControllerInputs = NonNullable<StageNodeWire['inputs']>;
export type FocusedControllerState = {
  generation: number;
  mode: 'neutral' | 'live-play' | 'live-paused';
  settlement?:
    | { kind: 'finished'; outcome: string; payload?: boolean | number | string }
    | { kind: 'cancelled' | 'faulted' };
};

export interface PreviewPosition {
  x: number;
  y: number;
}

export type StageViewportInspectionMode =
  | 'final'
  | 'solo-r'
  | 'solo-g'
  | 'solo-b'
  | 'solo-a'
  | 'visual-mask'
  | 'deformation-weights'
  | 'unclipped'
  | 'compositing-bypass';

export const STAGE_OUTPUT_INSPECTION_MODES = [
  'final',
  'no-postprocess',
  'bloom-threshold',
  'bloom',
  'hdr-intensity',
] as const;
export type StageOutputInspectionMode = (typeof STAGE_OUTPUT_INSPECTION_MODES)[number];

const STAGE_OUTPUT_INSPECTION_BLOCKS = [
  'missing-output',
  'no-postprocess',
  'sdr-output',
  'bloom-disabled',
  'hdr-fallback',
] as const;
export type StageOutputInspectionBlock = (typeof STAGE_OUTPUT_INSPECTION_BLOCKS)[number];

/** One output of the previewed Stage, by its position in `outputs`. */
export interface StageOutputInspectionTarget {
  index: number;
  mode: StageOutputInspectionMode;
}

export interface StageOutputInspectionReport extends StageOutputInspectionTarget {
  resolved: boolean;
  width: number;
  height: number;
  requestedPipeline: 'sdr' | 'hdr';
  effectivePipeline: 'sdr' | 'hdr';
  format: 'rgba8' | 'rgba16f';
  passes: number;
  bytes: number;
  fallbackReason: string;
  failure: string;
  /** Why each mode cannot be shown, or null when it can. */
  unavailable: Record<StageOutputInspectionMode, StageOutputInspectionBlock | null>;
}

export type StageViewportWeightChannel = 'all' | 'r' | 'g' | 'b' | 'a';

export interface StageViewportInspectionOptions {
  mode: StageViewportInspectionMode;
  weightChannel: StageViewportWeightChannel;
  showNeutralGrid: boolean;
  showDisplacedGrid: boolean;
  showConservativeBounds: boolean;
  showRenderSurfacePreview: boolean;
  output: StageOutputInspectionTarget | null;
}

export interface StageViewportInspectionConfig extends StageViewportInspectionOptions {
  projectInstanceId: string;
  recordId: string;
  revision: string;
  requestSeq: number;
  selectionPath: string[];
}

export interface StageViewportInspectionSurfaceEntry {
  kind: 'output' | 'group' | 'world' | 'layout' | 'shadow';
  label: string;
  width: number;
  height: number;
  bytes: number;
  filterViews: number;
  depth: boolean;
}

export type FocusedAudioAction =
  | 'play'
  | 'stop'
  | 'solo-source'
  | 'solo-video'
  | 'trigger'
  | 'restart';
export type FocusedAudioCamera = 'authored' | 'workspace';

export interface StageViewportInspectionSnapshot {
  projectInstanceId: string;
  recordId: string;
  revision: string;
  requestSeq: number;
  selectionPath: string[];
  mode: StageViewportInspectionMode;
  weightChannel: StageViewportWeightChannel;
  selectionResolved: boolean;
  hasCompositing: boolean;
  hasVisualMask: boolean;
  hasDeformation: boolean;
  hasDeformationWeights: boolean;
  hasGrid: boolean;
  gridCols: number;
  gridRows: number;
  hasLocalGroupBounds: boolean;
  isClipped: boolean;
  missingContext: boolean;
  surfacePoolUsed: number;
  surfacePoolCapacity: number;
  producerUsed: number;
  producerCapacity: number;
  viewUsed: number;
  viewCapacity: number;
  effectWorkingSetBytes: number;
  effectWorkingSetCapacityBytes: number;
  flattenedGroups: number;
  maxFlattenDepth: number;
  blurredGroups: number;
  liveOutputSurfaces: number;
  surfaces: StageViewportInspectionSurfaceEntry[];
  diagnostics: string[];
  audioReadouts: string[];
  output: StageOutputInspectionReport | null;
}

export function defaultStageViewportInspectionOptions(): StageViewportInspectionOptions {
  return {
    mode: 'final',
    weightChannel: 'all',
    showNeutralGrid: false,
    showDisplacedGrid: false,
    showConservativeBounds: false,
    showRenderSurfacePreview: false,
    output: null,
  };
}

export function isStageViewportInspectionActive(options: StageViewportInspectionOptions): boolean {
  return (
    options.mode !== 'final' ||
    options.showNeutralGrid ||
    options.showDisplacedGrid ||
    options.showConservativeBounds ||
    options.showRenderSurfacePreview ||
    options.output !== null
  );
}

const STAGE_VIEWPORT_INSPECTION_MODES = new Set<StageViewportInspectionMode>([
  'final',
  'solo-r',
  'solo-g',
  'solo-b',
  'solo-a',
  'visual-mask',
  'deformation-weights',
  'unclipped',
  'compositing-bypass',
]);

const STAGE_VIEWPORT_WEIGHT_CHANNELS = new Set<StageViewportWeightChannel>([
  'all',
  'r',
  'g',
  'b',
  'a',
]);

const STAGE_VIEWPORT_INSPECTION_SURFACE_KINDS = new Set<
  StageViewportInspectionSurfaceEntry['kind']
>(['output', 'group', 'world', 'layout', 'shadow']);

export function isStageViewportInspectionMode(
  value: unknown,
): value is StageViewportInspectionMode {
  return (
    typeof value === 'string' &&
    STAGE_VIEWPORT_INSPECTION_MODES.has(value as StageViewportInspectionMode)
  );
}

export function isStageViewportWeightChannel(value: unknown): value is StageViewportWeightChannel {
  return (
    typeof value === 'string' &&
    STAGE_VIEWPORT_WEIGHT_CHANNELS.has(value as StageViewportWeightChannel)
  );
}

function isStageOutputInspectionTarget(value: unknown): value is StageOutputInspectionTarget {
  return (
    isRecord(value) &&
    typeof value.index === 'number' &&
    Number.isSafeInteger(value.index) &&
    value.index >= 0 &&
    STAGE_OUTPUT_INSPECTION_MODES.some((mode) => mode === value.mode)
  );
}

function isStageOutputInspectionReport(value: unknown): value is StageOutputInspectionReport {
  if (!isRecord(value) || !isStageOutputInspectionTarget(value)) return false;
  const report: Record<string, unknown> = { ...value };
  const unavailable = report.unavailable;
  return (
    typeof report.resolved === 'boolean' &&
    [report.width, report.height, report.passes, report.bytes].every(
      (entry) => typeof entry === 'number' && Number.isSafeInteger(entry) && entry >= 0,
    ) &&
    [report.requestedPipeline, report.effectivePipeline].every(
      (entry) => entry === 'sdr' || entry === 'hdr',
    ) &&
    (report.format === 'rgba8' || report.format === 'rgba16f') &&
    typeof report.fallbackReason === 'string' &&
    typeof report.failure === 'string' &&
    isRecord(unavailable) &&
    STAGE_OUTPUT_INSPECTION_MODES.every(
      (mode) =>
        unavailable[mode] === null ||
        STAGE_OUTPUT_INSPECTION_BLOCKS.some((block) => block === unavailable[mode]),
    )
  );
}

export function isStageViewportInspectionConfig(
  value: unknown,
): value is StageViewportInspectionConfig {
  return (
    isRecord(value) &&
    typeof value.projectInstanceId === 'string' &&
    value.projectInstanceId.length > 0 &&
    typeof value.recordId === 'string' &&
    value.recordId.length > 0 &&
    typeof value.revision === 'string' &&
    value.revision.length > 0 &&
    typeof value.requestSeq === 'number' &&
    Number.isSafeInteger(value.requestSeq) &&
    value.requestSeq > 0 &&
    Array.isArray(value.selectionPath) &&
    value.selectionPath.every((entry) => typeof entry === 'string' && entry.length > 0) &&
    isStageViewportInspectionMode(value.mode) &&
    isStageViewportWeightChannel(value.weightChannel) &&
    typeof value.showNeutralGrid === 'boolean' &&
    typeof value.showDisplacedGrid === 'boolean' &&
    typeof value.showConservativeBounds === 'boolean' &&
    typeof value.showRenderSurfacePreview === 'boolean' &&
    (value.output === null || isStageOutputInspectionTarget(value.output))
  );
}

function isStageViewportInspectionSurfaceEntry(
  value: unknown,
): value is StageViewportInspectionSurfaceEntry {
  return (
    isRecord(value) &&
    typeof value.kind === 'string' &&
    STAGE_VIEWPORT_INSPECTION_SURFACE_KINDS.has(
      value.kind as StageViewportInspectionSurfaceEntry['kind'],
    ) &&
    typeof value.label === 'string' &&
    typeof value.width === 'number' &&
    Number.isInteger(value.width) &&
    value.width >= 0 &&
    typeof value.height === 'number' &&
    Number.isInteger(value.height) &&
    value.height >= 0 &&
    typeof value.bytes === 'number' &&
    Number.isFinite(value.bytes) &&
    value.bytes >= 0 &&
    typeof value.filterViews === 'number' &&
    Number.isInteger(value.filterViews) &&
    value.filterViews >= 0 &&
    typeof value.depth === 'boolean'
  );
}

export function isStageViewportInspectionSnapshot(
  value: unknown,
): value is StageViewportInspectionSnapshot {
  const isNonNegInt = (entry: unknown) =>
    typeof entry === 'number' && Number.isSafeInteger(entry) && entry >= 0;
  return (
    isRecord(value) &&
    typeof value.projectInstanceId === 'string' &&
    typeof value.recordId === 'string' &&
    typeof value.revision === 'string' &&
    isNonNegInt(value.requestSeq) &&
    Array.isArray(value.selectionPath) &&
    value.selectionPath.every((entry) => typeof entry === 'string' && entry.length > 0) &&
    isStageViewportInspectionMode(value.mode) &&
    isStageViewportWeightChannel(value.weightChannel) &&
    typeof value.selectionResolved === 'boolean' &&
    typeof value.hasCompositing === 'boolean' &&
    typeof value.hasVisualMask === 'boolean' &&
    typeof value.hasDeformation === 'boolean' &&
    typeof value.hasDeformationWeights === 'boolean' &&
    typeof value.hasGrid === 'boolean' &&
    isNonNegInt(value.gridCols) &&
    isNonNegInt(value.gridRows) &&
    typeof value.hasLocalGroupBounds === 'boolean' &&
    typeof value.isClipped === 'boolean' &&
    typeof value.missingContext === 'boolean' &&
    isNonNegInt(value.surfacePoolUsed) &&
    isNonNegInt(value.surfacePoolCapacity) &&
    isNonNegInt(value.producerUsed) &&
    isNonNegInt(value.producerCapacity) &&
    isNonNegInt(value.viewUsed) &&
    isNonNegInt(value.viewCapacity) &&
    isNonNegInt(value.effectWorkingSetBytes) &&
    isNonNegInt(value.effectWorkingSetCapacityBytes) &&
    isNonNegInt(value.flattenedGroups) &&
    isNonNegInt(value.maxFlattenDepth) &&
    isNonNegInt(value.blurredGroups) &&
    isNonNegInt(value.liveOutputSurfaces) &&
    Array.isArray(value.surfaces) &&
    value.surfaces.every((entry) => isStageViewportInspectionSurfaceEntry(entry)) &&
    Array.isArray(value.diagnostics) &&
    value.diagnostics.every((entry) => typeof entry === 'string') &&
    Array.isArray(value.audioReadouts) &&
    value.audioReadouts.every((entry) => typeof entry === 'string') &&
    (value.output === null || isStageOutputInspectionReport(value.output))
  );
}

export interface StageViewportEditConfig {
  configurationId: string;
  routeId: string;
  projectInstanceId: string;
  recordId: string;
  ownerKind?: 'stage-preview' | 'composition-preview' | 'room-preview';
  revision: string;
  nodePath: string[];
  selectionPath?: string[];
  selectionPaths?: string[][];
  modelNode?: number;
  space?: 'canvas-2d' | 'world-3d';
  tool?: 'select' | 'move' | 'rotate' | 'scale' | 'pivot';
  orientation?: 'local' | 'world';
  axis?: 'free' | 'x' | 'y' | 'z';
  hostInput?: boolean;
  pickOnly?: boolean;
  showGrid?: boolean;
  pivotEdit?: boolean;
  snap?: StageViewportSnapConfig;
  viewportShortcuts: StageViewportShortcutBindings;
}

export type PreviewShortcutMode = Exclude<PreviewShortcutFrameMode, 'unrelated'>;

export interface StageViewportShortcutBinding {
  ctrl: boolean;
  meta: boolean;
  alt: boolean;
  shift: boolean;
  key?: string;
  code?: string;
}

export type StageViewportShortcutBindings = Record<
  ViewportHotkeyId,
  StageViewportShortcutBinding[]
>;

export function effectiveViewportShortcutBindings(
  overrides: EditorHotkeyOverrides | undefined,
  platform: HotkeyPlatform,
): StageViewportShortcutBindings {
  return Object.fromEntries(
    VIEWPORT_HOTKEY_IDS.map((id) => [
      id,
      resolveEffectiveEditorHotkeys(id, overrides, platform).map((chord) => {
        const parsed = parseHotkey(chord, platform);
        return {
          ctrl: parsed.ctrl,
          meta: parsed.meta,
          alt: parsed.alt,
          shift: parsed.shift,
          ...(typeof parsed.key === 'string' && parsed.key.length > 0 ? { key: parsed.key } : {}),
          ...(typeof parsed.code === 'string' && parsed.code.length > 0
            ? { code: parsed.code }
            : {}),
        };
      }),
    ]),
  ) as StageViewportShortcutBindings;
}

function isNonControlShortcutToken(value: unknown): value is string {
  if (typeof value !== 'string' || value.length === 0 || value.length > 32) return false;
  for (let index = 0; index < value.length; index += 1) {
    const code = value.charCodeAt(index);
    if (code <= 0x20 || code === 0x7f) return false;
  }
  return true;
}

function isStageViewportShortcutBinding(value: unknown): value is StageViewportShortcutBinding {
  if (!isRecord(value)) return false;
  const allowedKeys = new Set(['ctrl', 'meta', 'alt', 'shift', 'key', 'code']);
  if (!Object.keys(value).every((key) => allowedKeys.has(key))) return false;
  if (
    typeof value.ctrl !== 'boolean' ||
    typeof value.meta !== 'boolean' ||
    typeof value.alt !== 'boolean' ||
    typeof value.shift !== 'boolean'
  ) {
    return false;
  }
  const hasKey = value.key !== undefined;
  const hasCode = value.code !== undefined;
  if (!hasKey && !hasCode) return false;
  if (hasKey && !isNonControlShortcutToken(value.key)) return false;
  if (hasCode && !isNonControlShortcutToken(value.code)) return false;
  return true;
}

function isStageViewportShortcutBindings(value: unknown): value is StageViewportShortcutBindings {
  if (!isRecord(value)) return false;
  const keys = Object.keys(value);
  if (keys.length !== VIEWPORT_HOTKEY_IDS.length) return false;
  return VIEWPORT_HOTKEY_IDS.every((id) => {
    const bindings = value[id];
    return (
      Array.isArray(bindings) &&
      bindings.length <= 8 &&
      bindings.every((binding) => isStageViewportShortcutBinding(binding))
    );
  });
}

function normalizeViewportKeyToken(value: string | undefined): string {
  const raw = value ?? '';
  if (raw === ' ') return 'space';
  const lower = raw.toLowerCase();
  if (lower === 'esc') return 'escape';
  if (lower === 'spacebar' || lower === 'space') return 'space';
  if (lower === 'return') return 'enter';
  if (lower === 'del') return 'delete';
  if (lower === 'up') return 'arrowup';
  if (lower === 'down') return 'arrowdown';
  if (lower === 'left') return 'arrowleft';
  if (lower === 'right') return 'arrowright';
  return lower;
}

export function matchesStageViewportShortcutBinding(
  event: Pick<KeyboardEvent, 'ctrlKey' | 'metaKey' | 'altKey' | 'shiftKey' | 'key' | 'code'>,
  binding: StageViewportShortcutBinding,
): boolean {
  if (
    Boolean(event.ctrlKey) !== binding.ctrl ||
    Boolean(event.metaKey) !== binding.meta ||
    Boolean(event.altKey) !== binding.alt ||
    Boolean(event.shiftKey) !== binding.shift
  ) {
    return false;
  }
  if (binding.code !== undefined) {
    return (event.code ?? '').toLowerCase() === binding.code.toLowerCase();
  }
  const wanted = normalizeViewportKeyToken(binding.key);
  const key = normalizeViewportKeyToken(event.key);
  const code = normalizeViewportKeyToken(event.code);
  if (wanted === key || wanted === code) return true;
  return (
    wanted.length === 1 &&
    /^[a-z0-9]$/u.test(wanted) &&
    (code === `key${wanted}` || code === `digit${wanted}`)
  );
}

export interface StageViewportSnapConfig {
  enabled: boolean;
  moveStep: number;
  rotateStepDeg: number;
  scaleStep: number;
}

/** Editor preferences, independent of the focused document and edit lease. */
export interface WorldViewportStyle {
  gizmoSize: number;
  gizmoThickness: number;
  gizmoOpacity: number;
  pickTolerance: number;
  selectionStyle: 'silhouette' | 'bounds' | 'both';
  outlineWidth: number;
  editableColor: string;
  readOnlyColor: string;
  occludedBounds: boolean;
}

export function defaultWorldViewportStyle(): WorldViewportStyle {
  return {
    gizmoSize: 80,
    gizmoThickness: 1.5,
    gizmoOpacity: 1,
    pickTolerance: 0.1,
    selectionStyle: 'both',
    outlineWidth: 2,
    editableColor: '#ff9d32',
    readOnlyColor: '#b38aff',
    occludedBounds: true,
  };
}

export const WORLD_VIEWPORT_STYLE_RANGES = {
  gizmoSize: [36, 200],
  gizmoThickness: [0.25, 2.5],
  gizmoOpacity: [0.25, 1],
  pickTolerance: [0, 0.25],
  outlineWidth: [1, 10],
} as const;

export function normalizeWorldViewportStyle(value: unknown): WorldViewportStyle {
  const defaults = defaultWorldViewportStyle();
  if (!isRecord(value)) return defaults;
  for (const key of Object.keys(
    WORLD_VIEWPORT_STYLE_RANGES,
  ) as (keyof typeof WORLD_VIEWPORT_STYLE_RANGES)[]) {
    const number = value[key];
    const [min, max] = WORLD_VIEWPORT_STYLE_RANGES[key];
    if (typeof number === 'number' && Number.isFinite(number))
      defaults[key] = Math.min(max, Math.max(min, number));
  }
  for (const key of ['editableColor', 'readOnlyColor'] as const) {
    const color = value[key];
    if (typeof color === 'string' && /^#[0-9a-f]{6}$/i.test(color))
      defaults[key] = color.toLowerCase();
  }
  if (
    value.selectionStyle === 'silhouette' ||
    value.selectionStyle === 'bounds' ||
    value.selectionStyle === 'both'
  )
    defaults.selectionStyle = value.selectionStyle;
  if (typeof value.occludedBounds === 'boolean') defaults.occludedBounds = value.occludedBounds;
  return defaults;
}

export function isWorldViewportStyle(value: unknown): value is WorldViewportStyle {
  if (!isRecord(value) || Object.keys(value).length !== 9) return false;
  const within = (key: string, min: number, max: number) => {
    const number = value[key];
    return typeof number === 'number' && Number.isFinite(number) && number >= min && number <= max;
  };
  const color = (key: string) =>
    typeof value[key] === 'string' && /^#[0-9a-f]{6}$/i.test(value[key]);
  return (
    Object.entries(WORLD_VIEWPORT_STYLE_RANGES).every(([key, [min, max]]) =>
      within(key, min, max),
    ) &&
    (value.selectionStyle === 'silhouette' ||
      value.selectionStyle === 'bounds' ||
      value.selectionStyle === 'both') &&
    color('editableColor') &&
    color('readOnlyColor') &&
    typeof value.occludedBounds === 'boolean'
  );
}

export function defaultStageViewportSnap(
  space: StageViewportEditConfig['space'],
): StageViewportSnapConfig {
  return {
    enabled: false,
    moveStep: space === 'world-3d' ? 0.25 : 8,
    rotateStepDeg: 15,
    scaleStep: 0.1,
  };
}

export function isStageViewportSnapConfig(value: unknown): value is StageViewportSnapConfig {
  return (
    isRecord(value) &&
    Object.keys(value).length === 4 &&
    typeof value.enabled === 'boolean' &&
    ['moveStep', 'rotateStepDeg', 'scaleStep'].every(
      (key) =>
        typeof value[key] === 'number' &&
        Number.isFinite(value[key]) &&
        Math.fround(value[key] as number) > 0 &&
        Number.isFinite(Math.fround(value[key] as number)),
    )
  );
}

// High-frequency, lease/configuration-scoped input, not an acknowledged
// command. The host owns capture; WASM owns all spatial evaluation.
export type StageViewportInput = {
  configurationId: string;
  routeId: string;
} & (
  | {
      kind: 'down' | 'move' | 'up';
      point: [number, number];
      pointerId: number;
      button: number;
      buttons: number;
      shiftKey: boolean;
      altKey?: boolean;
      ctrlKey?: boolean;
      metaKey?: boolean;
      spaceKey?: boolean;
    }
  | { kind: 'wheel'; point: [number, number]; delta: number }
  | { kind: 'hover-clear' }
  | {
      kind: 'hover';
      point: [number, number];
      hoverEpoch: number;
      shiftKey: boolean;
      ctrlKey: boolean;
      altKey: boolean;
      metaKey: boolean;
      spaceKey: boolean;
    }
  | { kind: 'drop'; point: [number, number]; record: CanvasDropRecord }
  | { kind: 'fly'; delta: [number, number, number] }
  | { kind: 'frame' | 'clear-selection' }
  | { kind: 'cancel' }
);

export type ViewportTransform = {
  position?: [number, number, number];
  rotationDeg?: [number, number, number];
  scale?: [number, number, number];
  pivot?: [number, number, number];
};

export type ViewportBounds = { x: number; y: number; width: number; height: number };
export type ViewportAttachmentGeometry =
  | {
      kind: 'input-box';
      regionId: string;
      minimum: [number, number, number];
      maximum: [number, number, number];
    }
  | { kind: 'drop-plane'; bounds: ViewportBounds };
export type ViewportStageParameters = Record<string, number | [number, number]>;
export type ViewportGestureIntent =
  | { kind: 'group'; transforms: { nodePath: string[]; transform: ViewportTransform }[] }
  | { kind: 'bounds'; bounds: ViewportBounds }
  | { kind: 'attachment'; geometry: ViewportAttachmentGeometry }
  | { kind: 'model-node'; key: string; transform: ViewportTransform }
  | { kind: 'stage-parameter'; parameters: ViewportStageParameters };

// Group edits carry one common operation, expressed as local TRS fields.
// Unlike single-node rotation and scale, they also move every root's pivot.
export function viewportGroupTransformTool(value: unknown): 'move' | 'rotate' | 'scale' | null {
  if (!isRecord(value) || !isFiniteVec3(value.position)) return null;
  const keys = Object.keys(value);
  if (keys.length === 1) return 'move';
  if (keys.length !== 2) return null;
  if (isFiniteVec3(value.rotationDeg)) return 'rotate';
  if (isFiniteVec3(value.scale) && value.scale.every((component) => component !== 0))
    return 'scale';
  return null;
}

export type StageViewportDragEvent = {
  version: 1;
  type: 'stage-viewport-drag';
  configurationId: string;
  routeId: string;
  dragId: string;
  handle?: string;
  deltaSummary?: string;
  localFallback?: boolean;
} & (
  | {
      phase: 'begin';
      nodePath?: string[];
      nodePaths?: never;
      intentKind?: 'bounds' | 'attachment' | 'model-node' | 'stage-parameter';
    }
  | { phase: 'begin'; nodePaths: string[][]; nodePath?: never; intentKind: 'group' }
  | { phase: 'cancel' }
  | {
      phase: 'update' | 'release';
      position: [number, number, number];
      transform?: never;
      intent?: never;
    }
  | { phase: 'update' | 'release'; transform: ViewportTransform; position?: never; intent?: never }
  | {
      phase: 'update' | 'release';
      intent: ViewportGestureIntent;
      position?: never;
      transform?: never;
    }
);

export type StageViewportSelectionEvent = {
  version: 1;
  type: 'stage-viewport-selection';
  configurationId: string;
  routeId: string;
  selectionPath: string[];
  selectionPaths?: string[][];
  modelNode?: number;
};
export type RoomViewportMount = {
  slotId: string;
  stageId: string;
  compositionId?: string;
};
export type RoomViewportSelectionEvent = {
  version: 1;
  type: 'room-viewport-selection';
  configurationId: string;
  routeId: string;
  revision: string;
  mount: RoomViewportMount | null;
  open: boolean;
};
export const CANVAS_DROP_MIME = 'application/x-noveltea-canvas-record';
export type CanvasDropRecord = {
  projectInstanceId: string;
  collection:
    | 'assets'
    | 'animations'
    | 'compositions'
    | 'characters'
    | 'interactables'
    | 'materials';
  id: string;
};
export function isCanvasDropRecord(value: unknown): value is CanvasDropRecord {
  return (
    isRecord(value) &&
    Object.keys(value).length === 3 &&
    typeof value.projectInstanceId === 'string' &&
    value.projectInstanceId.length > 0 &&
    typeof value.collection === 'string' &&
    ['assets', 'animations', 'compositions', 'characters', 'interactables', 'materials'].includes(
      value.collection,
    ) &&
    typeof value.id === 'string' &&
    /^[a-z][a-z0-9-]*$/.test(value.id)
  );
}
export type StageViewportDropEvent = {
  version: 1;
  type: 'stage-viewport-drop';
  routeId: string;
  configurationId: string;
  revision: string;
  record: CanvasDropRecord;
  point: [number, number];
};
export const STAGE_VIEWPORT_CURSORS = [
  'default',
  'move',
  'grab',
  'grabbing',
  'ew-resize',
  'ns-resize',
  'nesw-resize',
  'nwse-resize',
  'crosshair',
] as const;
export type StageViewportCursor = (typeof STAGE_VIEWPORT_CURSORS)[number];
export type StageViewportHoverEvent = {
  version: 1;
  type: 'stage-viewport-hover';
  configurationId: string;
  routeId: string;
  hoverEpoch: number;
  cursor: StageViewportCursor;
};
export function isStageViewportHoverInput(
  value: unknown,
): value is Extract<StageViewportInput, { kind: 'hover' }> {
  return (
    isRecord(value) &&
    value.kind === 'hover' &&
    typeof value.configurationId === 'string' &&
    value.configurationId.length > 0 &&
    typeof value.routeId === 'string' &&
    value.routeId.length > 0 &&
    typeof value.hoverEpoch === 'number' &&
    Number.isSafeInteger(value.hoverEpoch) &&
    value.hoverEpoch > 0 &&
    Array.isArray(value.point) &&
    value.point.length === 2 &&
    value.point.every((v) => typeof v === 'number' && Number.isFinite(v) && v >= 0 && v <= 1) &&
    ['shiftKey', 'ctrlKey', 'altKey', 'metaKey', 'spaceKey'].every(
      (key) => typeof value[key] === 'boolean',
    )
  );
}
export type StageViewportShortcutEvent = {
  version: 1;
  type: 'stage-viewport-shortcut';
  configurationId: string;
  routeId: string;
  tool: 'select' | 'move' | 'rotate' | 'scale' | 'orientation' | 'pivot' | 'toggleCameraPreview';
};
export type StageViewportEvent =
  | StageViewportDragEvent
  | StageViewportSelectionEvent
  | RoomViewportSelectionEvent
  | StageViewportDropEvent
  | StageViewportHoverEvent
  | StageViewportShortcutEvent;

function isViewportPath(value: unknown, allowComposition = false): value is string[] {
  return (
    Array.isArray(value) &&
    value.length > 0 &&
    value.length <= 128 &&
    value.every(
      (id) =>
        typeof id === 'string' &&
        (/^[a-z][a-z0-9-]*$/.test(id) || (allowComposition && id === 'composition:')),
    )
  );
}

function isViewportPaths(value: unknown, allowComposition = false): value is string[][] {
  return (
    Array.isArray(value) &&
    value.length <= 8192 &&
    value.every((path) => isViewportPath(path, allowComposition)) &&
    new Set(value.map((path) => JSON.stringify(path))).size === value.length
  );
}

// A single public mount boundary can identify an explicitly exposed input.
// Native overlay and CommandBus independently verify that declaration.
function isViewportEditPath(value: unknown): value is string[] {
  return (
    isViewportPath(value, true) &&
    value[0] !== 'composition:' &&
    value.at(-1) !== 'composition:' &&
    value.filter((id) => id === 'composition:').length <= 1
  );
}

function isViewportBounds(value: unknown): value is ViewportBounds {
  return (
    isRecord(value) &&
    Object.keys(value).length === 4 &&
    ['x', 'y', 'width', 'height'].every(
      (key) => typeof value[key] === 'number' && Number.isFinite(value[key]),
    ) &&
    (value.width as number) > 0 &&
    (value.height as number) > 0
  );
}

export function isViewportAttachmentGeometry(value: unknown): value is ViewportAttachmentGeometry {
  if (!isRecord(value)) return false;
  if (value.kind === 'drop-plane')
    return Object.keys(value).length === 2 && isViewportBounds(value.bounds);
  if (
    value.kind !== 'input-box' ||
    Object.keys(value).length !== 4 ||
    typeof value.regionId !== 'string' ||
    !entityIdPattern.test(value.regionId) ||
    !isFiniteVec3(value.minimum) ||
    !isFiniteVec3(value.maximum)
  )
    return false;
  const maximum = value.maximum;
  return value.minimum.every((component, index) => component < maximum[index]!);
}

export function isViewportStageParameters(value: unknown): value is ViewportStageParameters {
  if (!isRecord(value)) return false;
  const entries = Object.entries(value);
  if (!entries.length || entries.length > 64) return false;
  return entries.every(
    ([key, entry]) =>
      key.length > 0 &&
      key.length <= 128 &&
      (key.startsWith('compositing.mask.') || key.startsWith('deformation.')) &&
      ((typeof entry === 'number' && Number.isFinite(entry)) ||
        (Array.isArray(entry) &&
          entry.length === 2 &&
          typeof entry[0] === 'number' &&
          typeof entry[1] === 'number' &&
          Number.isFinite(entry[0]) &&
          Number.isFinite(entry[1]))),
  );
}

function isViewportGestureIntent(value: unknown): value is ViewportGestureIntent {
  if (isRecord(value) && value.kind === 'model-node')
    return (
      Object.keys(value).length === 3 &&
      typeof value.key === 'string' &&
      value.key.length > 0 &&
      value.key.length <= 1024 &&
      isViewportTransform(value.transform) &&
      !value.transform.pivot &&
      (!value.transform.scale || value.transform.scale.every((axis) => axis !== 0))
    );
  if (!isRecord(value) || Object.keys(value).length !== 2) return false;
  if (value.kind === 'bounds') return isViewportBounds(value.bounds);
  if (value.kind === 'attachment') return isViewportAttachmentGeometry(value.geometry);
  if (value.kind === 'stage-parameter') return isViewportStageParameters(value.parameters);
  if (
    value.kind !== 'group' ||
    !Array.isArray(value.transforms) ||
    !value.transforms.length ||
    value.transforms.length > 8192
  )
    return false;
  const tool = viewportGroupTransformTool(value.transforms[0]?.transform);
  return (
    tool !== null &&
    value.transforms.every(
      (entry) =>
        isRecord(entry) &&
        Object.keys(entry).length === 2 &&
        isViewportPath(entry.nodePath) &&
        viewportGroupTransformTool(entry.transform) === tool,
    ) &&
    new Set(value.transforms.map((entry) => JSON.stringify(entry.nodePath))).size ===
      value.transforms.length
  );
}

function isStageViewportEditConfig(value: unknown): value is StageViewportEditConfig {
  return (
    isRecord(value) &&
    ['configurationId', 'routeId', 'projectInstanceId', 'recordId', 'revision'].every(
      (key) => typeof value[key] === 'string' && (value[key] as string).length > 0,
    ) &&
    /^sha256:[0-9a-f]{64}$/.test(String(value.revision)) &&
    (value.ownerKind === undefined ||
      value.ownerKind === 'stage-preview' ||
      value.ownerKind === 'composition-preview' ||
      (value.ownerKind === 'room-preview' &&
        value.tool === 'select' &&
        Array.isArray(value.nodePath) &&
        value.nodePath.length === 0 &&
        value.selectionPath === undefined &&
        value.selectionPaths === undefined)) &&
    !Object.hasOwn(value, 'roomSemantics') &&
    !Object.hasOwn(value, 'roomSelection') &&
    Array.isArray(value.nodePath) &&
    value.nodePath.length <= 128 &&
    (value.nodePath.length === 0 || isViewportEditPath(value.nodePath)) &&
    (value.selectionPath === undefined ||
      (Array.isArray(value.selectionPath) &&
        value.selectionPath.length <= 128 &&
        value.selectionPath.every(
          (id) => typeof id === 'string' && (id === 'composition:' || /^[a-z][a-z0-9-]*$/.test(id)),
        ))) &&
    (value.modelNode === undefined ||
      (value.space === 'world-3d' &&
        value.ownerKind !== 'room-preview' &&
        typeof value.modelNode === 'number' &&
        Number.isInteger(value.modelNode) &&
        value.modelNode >= 0 &&
        value.modelNode <= 0xffffffff &&
        Array.isArray(value.selectionPath) &&
        value.selectionPath.length > 0 &&
        (value.selectionPaths === undefined ||
          (Array.isArray(value.selectionPaths) && value.selectionPaths.length === 1)))) &&
    (value.pickOnly === undefined ||
      (typeof value.pickOnly === 'boolean' && value.ownerKind !== 'room-preview')) &&
    (value.hostInput === undefined || typeof value.hostInput === 'boolean') &&
    (value.showGrid === undefined || typeof value.showGrid === 'boolean') &&
    (value.pivotEdit === undefined || typeof value.pivotEdit === 'boolean') &&
    (value.snap === undefined || isStageViewportSnapConfig(value.snap)) &&
    isStageViewportShortcutBindings(value.viewportShortcuts) &&
    (value.space === undefined || value.space === 'canvas-2d' || value.space === 'world-3d') &&
    (value.orientation === undefined ||
      value.orientation === 'local' ||
      value.orientation === 'world') &&
    (value.selectionPaths === undefined || isViewportPaths(value.selectionPaths, true)) &&
    (value.tool === undefined ||
      (typeof value.tool === 'string' &&
        ['select', 'move', 'rotate', 'scale', 'pivot'].includes(value.tool))) &&
    (value.axis === undefined ||
      (typeof value.axis === 'string' && ['free', 'x', 'y', 'z'].includes(value.axis)))
  );
}

function isFiniteVec3(value: unknown): value is [number, number, number] {
  return (
    Array.isArray(value) &&
    value.length === 3 &&
    value.every((v) => typeof v === 'number' && Number.isFinite(v))
  );
}

export function isViewportTransform(value: unknown): value is ViewportTransform {
  return (
    isRecord(value) &&
    (Object.keys(value).length === 1 ||
      (Object.keys(value).length === 2 && 'position' in value && 'pivot' in value)) &&
    Object.entries(value).every(
      ([key, v]) => ['position', 'rotationDeg', 'scale', 'pivot'].includes(key) && isFiniteVec3(v),
    )
  );
}

export type PreviewConnectionState =
  | 'missing'
  | 'loading'
  | 'connecting'
  | 'ready'
  | 'error'
  | 'disconnected';

export interface EnginePreviewSession {
  url: string;
  origin: string;
  sessionToken: string;
}

export interface PreviewTarget {
  collection?: string;
  entityId?: string;
  kind?: string;
  label?: string;
}

export type PreviewMode =
  | 'runtime'
  | 'material'
  | 'layout'
  | 'room'
  | 'stage'
  | 'scene'
  | 'character'
  | 'dialogue'
  | 'symbolic';

export type PreviewDocument =
  | { kind: 'symbolic'; target: PreviewTarget; label: string; revision?: string }
  | {
      kind:
        | 'shader-preview'
        | 'material-preview'
        | 'layout-preview'
        | 'room-preview'
        | 'stage-preview'
        | 'model-preview'
        | 'composition-preview'
        | 'text-style-preview'
        | 'scene-preview'
        | 'character-preview'
        | 'dialogue-preview';
      recordId: string;
      revision: string;
      data: Record<string, unknown>;
    };

const legacyPreviewDocumentSchemas = {
  'character-preview': 'noveltea.character-preview',
  'dialogue-preview': 'noveltea.dialogue-preview',
  'scene-preview': 'noveltea.scene-preview',
  'layout-preview': 'noveltea.layout-preview',
  'stage-preview': 'noveltea.stage-preview',
  'model-preview': 'noveltea.stage-preview',
  'composition-preview': 'noveltea.composition-preview',
  'text-style-preview': 'noveltea.stage-preview',
} as const;

type DataPreviewDocument = Exclude<PreviewDocument, { kind: 'symbolic' }>;

function hasCurrentLegacyPreviewSchema(document: DataPreviewDocument): boolean {
  const expected =
    legacyPreviewDocumentSchemas[document.kind as keyof typeof legacyPreviewDocumentSchemas];
  return expected === undefined || document.data.schema === expected;
}

export interface PreviewDiagnosticMessage {
  severity: 'info' | 'warning' | 'error';
  message: string;
  path?: string;
  target?: PreviewTarget;
}

export interface PreviewStateSnapshot {
  mode?: PreviewMode;
  target?: PreviewTarget;
  ready: boolean;
  detail?: Record<string, unknown>;
}

export const RMLUI_RASTER_SNAP_MODES = ['none', 'geometry', 'text', 'all'] as const;
export type RmlUiRasterSnapMode = (typeof RMLUI_RASTER_SNAP_MODES)[number];

export function normalizeRmlUiRasterSnapMode(value: unknown): RmlUiRasterSnapMode {
  return RMLUI_RASTER_SNAP_MODES.includes(value as RmlUiRasterSnapMode)
    ? (value as RmlUiRasterSnapMode)
    : 'all';
}

export const ENGINE_PREVIEW_ASSET_MEMORY_TARGETS = ['desktop', 'android', 'web'] as const;
export const ENGINE_PREVIEW_ASSET_MEMORY_PRESETS = ['low', 'balanced', 'high', 'custom'] as const;
export type EnginePreviewAssetMemoryTarget = (typeof ENGINE_PREVIEW_ASSET_MEMORY_TARGETS)[number];

export interface EnginePreviewAssetMemoryPolicy {
  target: EnginePreviewAssetMemoryTarget;
  preset: (typeof ENGINE_PREVIEW_ASSET_MEMORY_PRESETS)[number];
  preparedCpuBytes: number;
  gpuBytes: number;
  audioBytes: number;
  temporaryBytes: number;
  warmPreparedCpuBytes: number;
  warmGpuBytes: number;
  warmAudioBytes: number;
}

export interface EnginePreviewSettings {
  showFpsCounter?: boolean;
  fpsCap?: number;
  rmluiRasterSnap?: RmlUiRasterSnapMode;
  assetMemoryPolicy?: EnginePreviewAssetMemoryPolicy;
}

export type { PreviewDisplayProfile } from './preview-display';

export interface AuthoredPreviewEnvironment {
  profile: {
    name: string;
    nativeResolution: { width: number; height: number };
    scalePolicy: { ui: 'inherit' | 'ignore'; text: 'inherit' | 'ignore' };
  };
  project: {
    referenceResolution: { width: number; height: number };
    worldRasterPolicy: 'capped' | 'native';
    barColor: string;
    accessibility: {
      uiScale: { enabled: boolean; minimum: number; maximum: number };
      textScale: { enabled: boolean; minimum: number; maximum: number };
    };
  };
}

export interface RuntimeDebugEntityRef {
  type: string;
  id: string;
  collection?: string;
  label?: string;
}

export interface RuntimeDebugWaitingState {
  kind:
    | 'unloaded'
    | 'none'
    | 'continue'
    | 'choice'
    | 'navigation'
    | 'action'
    | 'title'
    | 'paused'
    | 'error'
    | 'unknown';
  canContinue: boolean;
  reason?: string;
}

export interface RuntimeDebugVariableSnapshot {
  id: string;
  label: string;
  type: string;
  value: unknown;
  defaultValue?: unknown;
  dirty?: boolean;
  overridden?: boolean;
}

export interface RuntimeDebugInventoryItemSnapshot {
  id: string;
  label: string;
  selected?: boolean;
  enabled?: boolean;
  location?: RuntimeDebugEntityRef;
}

export interface RuntimeDebugDialogueStagePresentationSnapshot {
  characterId: string;
  profileId: string;
  poseId: string;
  expressionId: string;
  appearanceId: string | null;
  position: number;
  offset: { x: number; y: number };
  scale: number;
  visible: boolean;
  weight: number;
}

export interface RuntimeDebugDialogueStageSlotSnapshot {
  id: string;
  speakerSync: boolean;
  speaking: boolean;
  presentation: RuntimeDebugDialogueStagePresentationSnapshot | null;
}

export type RuntimeDebugDialogueMediaContentSnapshot =
  | { kind: 'image'; assetId: string }
  | {
      kind: 'character';
      characterId: string;
      profileId: string;
      poseId: string;
      expressionId: string;
      appearanceId: string | null;
      weight: number;
    };

export interface RuntimeDebugDialogueMediaSlotSnapshot {
  id: string;
  visible: boolean;
  content: RuntimeDebugDialogueMediaContentSnapshot | null;
}

export interface RuntimeDebugDialoguePresentationSnapshot {
  stageSlots: RuntimeDebugDialogueStageSlotSnapshot[];
  mediaSlots: RuntimeDebugDialogueMediaSlotSnapshot[];
}

export interface RuntimeDebugChoiceSnapshot {
  kind: 'dialogue' | 'scene';
  id: string;
  label: string;
  enabled: boolean;
}

export interface RuntimeDebugNavigationSnapshot {
  exitId: string;
  direction: number;
  label: string;
  enabled: boolean;
}

export interface RuntimeDebugActionSnapshot {
  verbId: string;
  label: string;
  bindingOrder: string[];
  selectedCount: number;
  rank?: number;
  primary?: boolean;
  enabled: boolean;
  reason?: string;
}

export interface RuntimeDebugVerbOfferSnapshot {
  verbId: string;
  slotId: string;
  label: string;
  bindingOrder: string[];
  rank: number;
  primary: boolean;
}

export type PreviewInteractionSubject =
  | { kind: 'character'; id: string }
  | { kind: 'interactable'; id: string }
  | {
      kind: 'feature';
      ownerKind: 'room' | 'interactable';
      ownerId: string;
      featureId: string;
    };

export type PreviewClickableTarget =
  | { kind: 'subject'; subject: PreviewInteractionSubject; label: string }
  | { kind: 'exit'; exitId: string; label: string };

export interface RuntimeDebugAvailableInputsSnapshot {
  continue: boolean;
  choices: RuntimeDebugChoiceSnapshot[];
  navigation: RuntimeDebugNavigationSnapshot[];
  actions: RuntimeDebugActionSnapshot[];
  verbOffers: RuntimeDebugVerbOfferSnapshot[];
  verbMenuOpen: boolean;
  selectedSubjects: PreviewInteractionSubject[];
  clickableTargets: PreviewClickableTarget[];
}

export interface RuntimeDebugDiagnosticSnapshot {
  severity: 'info' | 'warning' | 'error';
  message: string;
  category?: string;
  path?: string;
  source?: RuntimeDebugEntityRef;
  scriptContext?: string;
  hookContext?: string;
  luaTraceback?: string;
}

export interface RuntimeDebugGameplayInstanceSnapshot {
  kind: 'room' | 'character' | 'interactable';
  id: string;
  declared: boolean;
  provenance: 'declared' | 'archetype' | 'compiled-definition' | 'clone';
  archetype: string | null;
  source: string | null;
}

export interface RuntimeDebugPublicationSnapshot {
  revision: number;
  presentationRevision: number;
  observationCount: number;
  actorCount: number;
  interactableCount: number;
  propCount: number;
  environmentCount: number;
  layoutCount: number;
  desiredAudioCount: number;
  gameplayInstances: RuntimeDebugGameplayInstanceSnapshot[];
}

export const RuntimeDebugCheckpointReadinessReason = {
  RuntimeTransactionActive: 0,
  RuntimeQueueUnsettled: 1,
  FlowStateNotSerializable: 2,
  ImmediateScriptInvocationActive: 3,
  SuspendedScriptInvocationActive: 4,
  PresentationBarrierActive: 5,
  ReconstructibleStateInvalid: 6,
  SaveProjectionFailed: 7,
  SaveValidationFailed: 8,
  SaveEncodingFailed: 9,
} as const;

export type RuntimeDebugCheckpointReadinessReason =
  (typeof RuntimeDebugCheckpointReadinessReason)[keyof typeof RuntimeDebugCheckpointReadinessReason];

export interface RuntimeDebugCheckpointIssueSnapshot {
  reason: RuntimeDebugCheckpointReadinessReason;
  code: string;
  message: string;
  hasBarrier: boolean;
}

export interface RuntimeDebugRetainedCheckpointSnapshot {
  revision: number;
  saveFileFormatVersion: number;
  project: string;
  projectVersion: string;
  saveContract: string;
  playTimeMs: number;
}

export interface RuntimeDebugReconstructibleActivitySnapshot {
  snapshotRevision: number;
  actorIdleCount: number;
  environmentLoopCount: number;
  desiredAudioCount: number;
}

export interface RuntimeDebugCheckpointReplayDistanceSnapshot {
  structuralGenerations: number;
  timeGenerations: number;
  playTimeMs: number;
}

export interface RuntimeDebugCheckpointSnapshot {
  readinessRevision: number;
  canCapture: boolean;
  issues: RuntimeDebugCheckpointIssueSnapshot[];
  presentationStatusRevision: number;
  activeBarrierCount: number;
  reconstructibleActivity: RuntimeDebugReconstructibleActivitySnapshot | null;
  retained: RuntimeDebugRetainedCheckpointSnapshot | null;
  replayDistance: RuntimeDebugCheckpointReplayDistanceSnapshot;
  thumbnailAvailable: boolean;
  thumbnailCapturePending: boolean;
}

export type RuntimeDebugSaveSnapshot = RuntimeDebugCheckpointSnapshot | Record<string, never>;

export type RuntimeFastForwardStopReason =
  | 'choice-available'
  | 'navigation-available'
  | 'action-available'
  | 'explicit-input'
  | 'blocking-ui'
  | 'ui-target-available'
  | 'error'
  | 'budget-exhausted'
  | 'stabilization-limit'
  | 'game-end'
  | 'unloaded'
  | 'unknown';

export interface RuntimeDeferredVideoWaitSnapshot {
  sessionGeneration: string;
  waitGeneration: string;
  assetIds: string[];
}

export interface RuntimeDebugSnapshot {
  requestId?: string;
  loaded: boolean;
  running: boolean;
  shellMode?: string;
  runtimeMode?: string;
  gameplayPaused?: boolean;
  entrypoint?: RuntimeDebugEntityRef;
  currentEntity?: RuntimeDebugEntityRef;
  currentRoomId?: string;
  currentMapId?: string;
  currentDialogueId?: string;
  waiting: RuntimeDebugWaitingState;
  availableInputs: RuntimeDebugAvailableInputsSnapshot;
  variables: RuntimeDebugVariableSnapshot[];
  inventory: RuntimeDebugInventoryItemSnapshot[];
  selectedSubjects: PreviewInteractionSubject[];
  diagnostics: RuntimeDebugDiagnosticSnapshot[];
  dialoguePresentation: RuntimeDebugDialoguePresentationSnapshot;
  saveSnapshot: RuntimeDebugSaveSnapshot;
  publication: RuntimeDebugPublicationSnapshot;
  deferredVideoWait?: RuntimeDeferredVideoWaitSnapshot;
  simulatedVideos?: string[];
}

export interface DevtoolsHostSurfaceSnapshot {
  logicalWidth: number;
  logicalHeight: number;
  framebufferWidth: number;
  framebufferHeight: number;
  framebufferScaleX: number;
  framebufferScaleY: number;
}

export interface DevtoolsHostSnapshot {
  platform: string;
  renderer: string;
  gpu: {
    vendor: string;
    device: string;
    acceleration: 'hardware' | 'software' | 'unknown';
  };
  videoHardware: {
    backend: string;
    status: 'not-probed' | 'unconfirmed' | 'unavailable' | 'confirmed' | 'browser-managed';
    reason: string;
  };
  videoOccurrences: Array<{
    identity: string;
    backend: string;
    mode: 'hardware' | 'software' | 'pending' | 'browser-managed' | 'unknown';
    fallbackReason: string;
  }>;
  hostGeneration: number | null;
  surface: DevtoolsHostSurfaceSnapshot;
}

export interface DevtoolsInputSnapshot {
  referenceX: number;
  referenceY: number;
  pointerValid: boolean;
  lastEvent: string;
  debugProcessed: boolean;
  debugConsumed: boolean;
  runtimeUiProcessed: boolean;
  runtimeUiConsumed: boolean;
  runtimeUiWantsPointer: boolean;
  gameplayEvent: boolean;
  gameplayAdmitted: boolean;
  gameplayBlockReason: string;
  governingLayout: string | null;
  governingLayoutMode: string;
}

export interface DevtoolsRmlUiElementSnapshot {
  documentId: string;
  tag: string;
  id: string;
  classes: string;
  pointerEvents: string;
}

export interface DevtoolsRmlUiContextSnapshot {
  name: string;
  label: string;
  lifecycleIdentity: string;
  plane: string;
  clock: string;
  inputMode: string;
  owner: string;
  scaleDomain: string;
  compositionGroup: number;
  compatibilityGroup: number;
  width: number;
  height: number;
  mediaQueryWidth: number;
  mediaQueryHeight: number;
  requestedUiScale: number;
  textScaleFactor: number;
  referenceToContextScaleX: number;
  referenceToContextScaleY: number;
  uiRasterScaleX: number;
  uiRasterScaleY: number;
  fontRasterScale: number;
  hasInspectableDocuments: boolean;
  mouseInteracting: boolean;
  recentEventProcessed: boolean;
  recentEventConsumed: boolean;
  hover: DevtoolsRmlUiElementSnapshot | null;
  focus: DevtoolsRmlUiElementSnapshot | null;
}

export interface DevtoolsWorldHotspotSnapshot {
  identity: string;
  label: string;
  conditionEligible: boolean;
  targetAvailable: boolean;
  target: string;
  highlight: string;
  cursor: string | null;
  preparedHitTarget: boolean;
  hitTestOrder: number | null;
  inputOrder: number | null;
  hitShape: string;
  hitShapeX: number | null;
  hitShapeY: number | null;
  hitShapeWidth: number | null;
  hitShapeHeight: number | null;
  hitBoundsX: number | null;
  hitBoundsY: number | null;
  hitBoundsWidth: number | null;
  hitBoundsHeight: number | null;
  underPointer: boolean;
  hovered: boolean;
  pressed: boolean;
}

export interface DevtoolsStageNodeSnapshot {
  key: {
    owner: {
      kind:
        | 'scene'
        | 'dialogue'
        | 'current-room'
        | 'room'
        | 'session'
        | 'shell'
        | 'continuous-stage';
      id: string | null;
      instance: string | null;
    };
    slot: string;
    compositionInstances: string[][];
    terminal: string[];
  };
  authored: { kind: 'stage' | 'composition'; record: string; path: string[] };
  occurrence: string;
  parent: string | null;
  visible: boolean;
  transient: boolean;
  controllerState: 'neutral' | 'unmounted' | 'mounted' | 'settled' | 'faulted' | null;
  controllerFault: string | null;
  attachments: (
    | 'visual'
    | 'mesh'
    | 'camera'
    | 'input-region'
    | 'layout-surface'
    | 'text'
    | 'controller'
  )[];
}

export interface DevtoolsStageOutputSnapshot {
  camera: string;
  viewport: number[];
  surface: string | null;
  projection: 'canvas' | 'orthographic' | 'perspective';
  admitsInput: boolean;
  transforms: { occurrence: string; world: number[] }[];
}

export interface DevtoolsSpatialHit {
  node: string;
  region: string;
  localPosition: number[];
  worldPosition: number[];
  rayDistance: number | null;
  uv: number[] | null;
  surfaceNormal: number[] | null;
}

export interface DevtoolsStageSnapshot {
  referenceX: number;
  referenceY: number;
  pointerValid: boolean;
  captureActive: boolean;
  underPointer: string | null;
  hovered: string | null;
  pressed: string | null;
  hotspots: DevtoolsWorldHotspotSnapshot[];
  nodes: DevtoolsStageNodeSnapshot[];
  outputs: DevtoolsStageOutputSnapshot[];
  hit: DevtoolsSpatialHit | null;
  controllerMode: FocusedControllerState['mode'] | null;
}

export interface DevtoolsToolingSnapshot {
  previewRunning: boolean;
  renderPerfLogging: boolean;
  nativeDebugUiAvailable: boolean;
  nativeDebugUiEnabled: boolean;
}

export interface DevtoolsSnapshot {
  host: DevtoolsHostSnapshot;
  input: DevtoolsInputSnapshot;
  rmlui: DevtoolsRmlUiContextSnapshot[];
  rmluiDebugger: { available: boolean; visible: boolean; context: string };
  stage: DevtoolsStageSnapshot;
  tooling: DevtoolsToolingSnapshot;
  runtime: RuntimeDebugSnapshot | null;
}

export type DevtoolsConsoleSeverity = 'info' | 'warning' | 'error';

export interface DevtoolsConsoleRecord {
  sequence: string;
  globalSequence: string;
  hostGeneration: string | null;
  runtimeGeneration: string | null;
  frame: string;
  severity: DevtoolsConsoleSeverity;
  category: string;
  message: string;
  source: { chunk: string; line: number | null } | null;
  generationMarker: boolean;
}

export interface DevtoolsConsoleDelta {
  afterSequence: string;
  earliestRetainedSequence: string;
  latestSequence: string;
  lostRecordCount: string;
  historyGap: boolean;
  records: DevtoolsConsoleRecord[];
}

export type DevtoolsTraceRecordKind =
  | 'input-routing'
  | 'debugger-mutation'
  | 'generation'
  | 'controller-preview';

export interface DevtoolsTraceElementRef {
  context: string;
  documentId: string;
  tag: string;
  id: string;
  classes: string;
  pointerEvents: string;
}

export interface DevtoolsTraceInputRouting {
  event: string;
  hostX: number | null;
  hostY: number | null;
  referenceX: number | null;
  referenceY: number | null;
  mouseButton: number | null;
  wheelX: number | null;
  wheelY: number | null;
  referenceValid: boolean;
  debugProcessed: boolean;
  debugConsumed: boolean;
  runtimeUiProcessed: boolean;
  runtimeUiConsumed: boolean;
  runtimeUiWantsPointer: boolean;
  gameplayEvent: boolean;
  gameplayAdmitted: boolean;
  gameplayBlockReason: string;
  governingLayout: string | null;
  governingLayoutMode: string;
  rmluiHover: DevtoolsTraceElementRef | null;
  rmluiFocus: DevtoolsTraceElementRef | null;
  worldEvaluated: boolean;
  worldConsumed: boolean;
  worldHit: string | null;
  worldHovered: string | null;
  worldPressed: string | null;
  worldTarget: string | null;
  spatial: {
    evaluated: boolean;
    hit: DevtoolsSpatialHit | null;
    layoutSurfaceCandidate: string | null;
    layoutSurfaceDocuments: string[];
    layoutSurfaceConsumed: boolean;
  };
}

export interface DevtoolsTraceRecord {
  sequence: string;
  firstSequence: string;
  globalSequence: string;
  firstGlobalSequence: string;
  hostGeneration: string | null;
  runtimeGeneration: string | null;
  kind: DevtoolsTraceRecordKind;
  category: string;
  repeatCount: number;
  firstFrame: string;
  lastFrame: string;
  input: DevtoolsTraceInputRouting | null;
  debuggerMutation: { sourceFrontend: string; operation: string } | null;
  detail: string;
  generationMarker: boolean;
}

export interface DevtoolsTraceDelta {
  afterSequence: string;
  earliestRetainedSequence: string;
  latestSequence: string;
  lostRecordCount: string;
  historyGap: boolean;
  records: DevtoolsTraceRecord[];
}

export type DevtoolsDiagnosticSeverity = 'info' | 'warning' | 'error' | 'fatal';

export interface DevtoolsDiagnostic {
  code: string;
  severity: DevtoolsDiagnosticSeverity;
  message: string;
  sourcePath: string;
  jsonPointer: string;
  causes: DevtoolsDiagnostic[];
}

export interface DevtoolsDebugReport {
  formatVersion: 1;
  build: {
    engineVersion: string;
    buildConfiguration: string;
    targetPlatform: string;
    hostPlatform: string;
    renderer: string;
  };
  capabilities: string[];
  snapshot: DevtoolsSnapshot;
  diagnostics: DevtoolsDiagnostic[];
  rmlui: {
    contexts: DevtoolsRmlUiContextSnapshot[];
    debugger: DevtoolsSnapshot['rmluiDebugger'];
  };
  console: DevtoolsConsoleDelta;
  trace: DevtoolsTraceDelta;
}

export interface RuntimeFastForwardResult {
  reason: RuntimeFastForwardStopReason;
  stepsApplied: number;
  ticksApplied: number;
  lastInput?: string;
  semanticInputBudget?: number;
  simulatedTickBudget?: number;
  stabilizationTickBudget?: number;
  simulatedSecondsBudget?: number;
  diagnostic?: string;
  finalSnapshot: RuntimeDebugSnapshot;
}

export type RuntimeDebugEventKind =
  | 'variable-set'
  | 'variable-reset'
  | 'inventory-give'
  | 'inventory-remove'
  | 'room-teleport'
  | 'instance-create'
  | 'instance-replace-configuration'
  | 'instance-clear-configuration'
  | 'instance-destroy'
  | 'room-exit-retarget'
  | 'object-select'
  | 'object-clear-selection'
  | 'action-run';

export interface RuntimeDebugEvent {
  requestId?: string;
  kind: RuntimeDebugEventKind;
  debugOnly: true;
  label: string;
  message?: string;
  target?: RuntimeDebugEntityRef;
  secondaryTargets?: RuntimeDebugEntityRef[];
  oldValue?: unknown;
  newValue?: unknown;
  rejected?: boolean;
}

const focusedSpeechAuditionSchema = z
  .object({
    rms: z.number().min(0).max(1),
    keyframes: z.array(visemeKeyframeSchema.omit({ locked: true })).max(2),
    continuous: z.boolean().optional(),
  })
  .strict()
  .refine(({ keyframes }) => keyframes.length < 2 || keyframes[0]!.timeMs < keyframes[1]!.timeMs);
export type FocusedSpeechAudition = z.infer<typeof focusedSpeechAuditionSchema>;

const scrubBoundary = z.number().int().min(0).max(0xffffffff);
const dialogueSpeechScrubSchema = z
  .object({
    voice: z
      .object({
        start: scrubBoundary,
        length: scrubBoundary,
        markers: z
          .array(revealTimingMarkerSchema.omit({ locked: true }))
          .min(2)
          .max(65_536),
      })
      .strict()
      .nullable(),
    expressions: z
      .array(
        z
          .object({
            id: entityIdSchema,
            start: scrubBoundary,
            end: scrubBoundary.optional(),
            order: z.number().int().nonnegative().safe(),
            expressionId: entityIdSchema,
            weight: z.number().min(0).max(1),
          })
          .strict(),
      )
      .max(65_536),
  })
  .strict();
export type FocusedDialogueSpeechScrub = z.infer<typeof dialogueSpeechScrubSchema>;

export type EditorToPreviewMessage =
  | { version: 1; type: 'play'; requestId: string }
  | { version: 1; type: 'stop'; requestId: string }
  | { version: 1; type: 'runtime-reset'; requestId: string }
  | {
      version: 1;
      type: 'preview-player-handle';
      requestId: string;
      leaseId: string;
      transportGeneration: number;
    }
  | {
      version: 1;
      type: 'preview-player-request';
      requestId: string;
      handle: PreviewPlayerHandle;
      operation: PreviewPlayerOperation;
    }
  | {
      version: 1;
      type: 'runtime-load-compiled-project';
      requestId: string;
      artifactHandle: string;
    }
  | {
      version: 1;
      type: 'runtime-install-prepared-video';
      requestId: string;
      videoHandle: string;
      sessionGeneration: string;
      waitGeneration: string;
    }
  | {
      version: 1;
      type: 'runtime-install-placeholder-video';
      requestId: string;
      sessionGeneration: string;
      waitGeneration: string;
      placeholderVideo: PlaceholderVideoTiming;
    }
  | { version: 1; type: 'runtime-start'; requestId: string }
  | { version: 1; type: 'runtime-stop'; requestId: string }
  | { version: 1; type: 'runtime-step'; requestId: string; deltaSeconds?: number }
  | { version: 1; type: 'runtime-continue'; requestId: string }
  | { version: 1; type: 'runtime-fast-forward-to-input'; requestId: string }
  | { version: 1; type: 'runtime-dialogue-choice'; requestId: string; edgeId: string }
  | { version: 1; type: 'runtime-scene-choice'; requestId: string; optionId: string }
  | { version: 1; type: 'runtime-navigate'; requestId: string; exitId: string }
  | {
      version: 1;
      type: 'runtime-select-subjects';
      requestId: string;
      subjects: PreviewInteractionSubject[];
    }
  | {
      version: 1;
      type: 'runtime-primary-activate';
      requestId: string;
      subject: PreviewInteractionSubject;
    }
  | {
      version: 1;
      type: 'runtime-open-verb-menu';
      requestId: string;
      subject: PreviewInteractionSubject;
    }
  | { version: 1; type: 'runtime-clear-subject-selection'; requestId: string }
  | {
      version: 1;
      type: 'runtime-run-interaction';
      requestId: string;
      verbId: string;
      bindings: Array<{ slotId: string; subject: PreviewInteractionSubject }>;
    }
  | { version: 1; type: 'runtime-request-debug-snapshot'; requestId: string }
  | { version: 1; type: 'devtools-request-snapshot'; requestId: string }
  | { version: 1; type: 'devtools-request-debug-report'; requestId: string }
  | { version: 1; type: 'devtools-clear-console'; requestId: string }
  | { version: 1; type: 'devtools-clear-trace'; requestId: string }
  | {
      version: 1;
      type: 'devtools-set-rmlui-debugger';
      requestId: string;
      visible: boolean;
      context: string;
    }
  | {
      version: 1;
      type: 'runtime-request-asset-profiler';
      requestId: string;
      mode: 'full' | 'delta';
      sessionId?: string;
      afterSequence?: string;
    }
  | {
      version: 1;
      type: 'runtime-set-variable';
      requestId: string;
      variableId: string;
      value: unknown;
    }
  | { version: 1; type: 'runtime-reset-variable'; requestId: string; variableId: string }
  | { version: 1; type: 'runtime-give-object'; requestId: string; objectId: string }
  | { version: 1; type: 'runtime-remove-inventory-object'; requestId: string; objectId: string }
  | { version: 1; type: 'runtime-teleport-room'; requestId: string; roomId: string }
  | {
      version: 1;
      type: 'runtime-create-instance';
      requestId: string;
      instanceKind: 'room' | 'character' | 'interactable';
      sourceKind: 'definition' | 'archetype' | 'compiled' | 'effective';
      sourceId: string;
    }
  | {
      version: 1;
      type: 'runtime-replace-instance-configuration';
      requestId: string;
      instanceKind: 'room' | 'character' | 'interactable';
      instanceId: string;
      sourceKind: 'archetype' | 'compiled' | 'effective';
      sourceId: string;
    }
  | {
      version: 1;
      type: 'runtime-clear-instance-configuration';
      requestId: string;
      instanceKind: 'room' | 'character' | 'interactable';
      instanceId: string;
    }
  | {
      version: 1;
      type: 'runtime-destroy-instance';
      requestId: string;
      instanceKind: 'room' | 'character' | 'interactable';
      instanceId: string;
    }
  | {
      version: 1;
      type: 'runtime-retarget-room-exit';
      requestId: string;
      roomId: string;
      exitId: string;
      targetRoomId: string;
    }
  | {
      version: 1;
      type: 'load-preview-document';
      requestId: string;
      document: PreviewDocument;
      environment?: AuthoredPreviewEnvironment;
    }
  | {
      version: 1;
      type: 'update-preview-document';
      requestId: string;
      document: PreviewDocument;
      environment?: AuthoredPreviewEnvironment;
    }
  | {
      version: 1;
      type: 'apply-focused-editor-document';
      requestId: string;
      applySequence: number;
      document: FocusedRecordPreviewDocument;
      retiredOverlayIds?: string[];
    }
  | {
      version: 1;
      type: 'apply-stage-transform-delta';
      requestId: string;
      applySequence: number;
      delta: StageTransformDelta;
    }
  | {
      version: 1;
      type: 'apply-stage-transient-patch';
      requestId: string;
      patch: StageTransientPatch;
    }
  | {
      version: 1;
      type: 'clear-stage-transient-patch';
      requestId: string;
      clear: StageTransientClear;
    }
  | {
      version: 1;
      type: 'mark-stage-transient-committed';
      requestId: string;
      clear: StageTransientClear;
    }
  | {
      version: 1;
      type: 'set-focused-preview-sample-time';
      requestId: string;
      generation: number;
      requestSeq: number;
      sampleTimeMs: number | null;
      textPlaybackAction?: 'sample' | 'advance' | 'click' | 'replay';
      revealMode?: 'ordinary' | 'instant' | 'click-ahead';
      videoTargetNodePath?: string[];
      speechAudition?: FocusedSpeechAudition;
      dialogueSpeechScrub?: FocusedDialogueSpeechScrub;
    }
  | ({
      version: 1;
      type: 'control-focused-simulation';
      requestId: string;
      generation: number;
    } & FocusedSimulationCommand)
  | {
      version: 1;
      type: 'set-focused-controller-mode';
      requestId: string;
      generation: number;
      requestSeq: number;
      action: FocusedControllerAction;
      inputs?: FocusedControllerInputs;
    }
  | {
      version: 1;
      type: 'set-focused-layout-feed-image';
      requestId: string;
      port: string;
      image: {
        width: number;
        height: number;
        rgbaBase64: string;
      } | null;
    }
  | {
      version: 1;
      type: 'clear-focused-layout-feed-images';
      requestId: string;
    }
  | {
      version: 1;
      type: 'set-focused-audio-audition';
      requestId: string;
      generation: number;
      action: FocusedAudioAction;
      camera: FocusedAudioCamera;
      nodePath?: string[];
    }
  | { version: 1; type: 'set-preview-mode'; requestId: string; mode: PreviewMode }
  | { version: 1; type: 'reset-stage-workspace-camera'; requestId: string }
  | {
      version: 1;
      type: 'set-stage-viewport-edit';
      requestId: string;
      configuration: StageViewportEditConfig | null;
    }
  | {
      version: 1;
      type: 'set-stage-viewport-inspection';
      requestId: string;
      inspection: StageViewportInspectionConfig | null;
    }
  | {
      version: 1;
      type: 'set-stage-viewport-style';
      requestId: string;
      style: WorldViewportStyle;
      canvasStyle?: WorldViewportStyle;
      showHitRegions: boolean;
      fadeHitRegions?: boolean;
    }
  | {
      version: 1;
      type: 'set-stage-camera-preview';
      requestId: string;
      preferences: CameraPreviewPlacement | null;
    }
  | {
      version: 1;
      type: 'finish-stage-viewport-drag';
      requestId: string;
      configurationId: string;
      dragId: string;
    }
  | {
      version: 1;
      type: 'clear-stage-viewport-overlays';
      requestId: string;
      configurationId: string;
    }
  | { version: 1; type: 'request-preview-state'; requestId: string }
  | { version: 1; type: 'set-engine-settings'; requestId: string; settings: EnginePreviewSettings }
  | {
      version: 1;
      type: 'set-preview-activity';
      requestId: string;
      active: boolean;
      visible?: boolean;
    }
  | {
      version: 1;
      type: 'set-preview-wheel-routing';
      requestId: string;
      policy: PreviewWheelPolicy;
      routeId: string;
    }
  | {
      version: 1;
      type: 'set-preview-shortcut-mode';
      requestId: string;
      mode: PreviewShortcutMode;
    }
  | { version: 1; type: 'request-preview-snapshot'; requestId: string; snapshotId: string };

export type PreviewToEditorMessage =
  | StageViewportEvent
  | {
      version: 1;
      type: 'stage-viewport-inspection';
      requestId: string;
      snapshot: StageViewportInspectionSnapshot;
    }
  | {
      version: 1;
      type: 'stage-camera-preview-preferences';
      configurationId: string;
      routeId: string;
      preferences: CameraPreviewPlacement;
    }
  | {
      version: 1;
      type: 'ready';
      capabilities: string[];
      hostGeneration: number;
      transportGeneration: number;
      activeShaderVariant: ShaderVariant;
    }
  | { version: 1; type: 'capabilities'; capabilities: string[] }
  | {
      version: 1;
      type: 'command-result';
      requestId: string;
      ok: boolean;
      error?: string;
      errorCode?: string;
    }
  | { version: 1; type: 'preview-state'; state: PreviewStateSnapshot }
  | {
      version: 1;
      type: 'preview-player-handle-result';
      requestId: string;
      handle: PreviewPlayerHandle;
    }
  | {
      version: 1;
      type: 'preview-player-result';
      requestId: string;
      requestHandle: PreviewPlayerHandle;
      response: PreviewPlayerNativeResponse;
    }
  | { version: 1; type: 'focused-simulation-state'; state: FocusedSimulationState | null }
  | ({ version: 1; type: 'focused-controller-state' } & FocusedControllerState)
  | { version: 1; type: 'preview-snapshot'; snapshotId: string; dataUrl: string }
  | {
      version: 1;
      type: 'runtime-debug-snapshot';
      requestId?: string;
      snapshot: RuntimeDebugSnapshot;
    }
  | {
      version: 1;
      type: 'devtools-snapshot';
      requestId?: string;
      snapshot: DevtoolsSnapshot;
    }
  | {
      version: 1;
      type: 'devtools-debug-report';
      requestId: string;
      report: DevtoolsDebugReport;
    }
  | { version: 1; type: 'devtools-console-delta'; delta: DevtoolsConsoleDelta }
  | { version: 1; type: 'devtools-trace-delta'; delta: DevtoolsTraceDelta }
  | {
      version: 1;
      type: 'runtime-asset-profiler';
      requestId: string;
      payload: AssetProfilerWirePayload;
    }
  | { version: 1; type: 'runtime-debug-event'; requestId?: string; event: RuntimeDebugEvent }
  | {
      version: 1;
      type: 'runtime-fast-forward-result';
      requestId: string;
      result: RuntimeFastForwardResult;
    }
  | { version: 1; type: 'preview-diagnostic'; diagnostic: PreviewDiagnosticMessage }
  | {
      version: 1;
      type: 'focused-document-applied';
      requestId: string;
      hostGeneration: number;
      applySequence: number;
      result: AppliedPreviewDocumentResult;
      diagnostics: PreviewDiagnosticMessage[];
    }
  | {
      version: 1;
      type: 'preview-diagnostics-replaced';
      scopeKey: string;
      diagnostics: PreviewDiagnosticMessage[];
    }
  | { version: 1; type: 'preview-object-selected'; objectId: string; position?: PreviewPosition }
  | { version: 1; type: 'preview-object-hovered'; objectId: string; position?: PreviewPosition }
  | { version: 1; type: 'preview-interacted'; interaction: 'pointer' | 'focus' }
  | {
      version: 1;
      type: 'preview-wheel';
      routeId: string;
      deltaX: number;
      deltaY: number;
      deltaMode: 0 | 1 | 2;
      shiftKey: boolean;
      ctrlKey: boolean;
      altKey: boolean;
      metaKey: boolean;
    }
  | { version: 1; type: 'fps-counter'; fps: number; frameTimeMs: number; fpsCap: number }
  | {
      version: 1;
      type: 'object-clicked';
      objectId: string;
      position: PreviewPosition;
      pointerPosition: PreviewPosition;
    }
  | { version: 1; type: 'runtime-error'; message: string };

export interface PreviewHelloMessage {
  type: 'noveltea-preview-hello';
  version: 1;
  sessionToken: string;
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isPosition(value: unknown): value is PreviewPosition {
  return (
    isRecord(value) &&
    typeof value.x === 'number' &&
    Number.isFinite(value.x) &&
    value.x >= 0 &&
    value.x <= 1 &&
    typeof value.y === 'number' &&
    Number.isFinite(value.y) &&
    value.y >= 0 &&
    value.y <= 1
  );
}

function isPreviewTarget(value: unknown): value is PreviewTarget {
  if (!isRecord(value)) return false;
  return (
    (value.collection === undefined || typeof value.collection === 'string') &&
    (value.entityId === undefined || typeof value.entityId === 'string') &&
    (value.kind === undefined || typeof value.kind === 'string') &&
    (value.label === undefined || typeof value.label === 'string')
  );
}

function isPreviewMode(value: unknown): value is PreviewMode {
  return [
    'runtime',
    'material',
    'layout',
    'room',
    'stage',
    'scene',
    'character',
    'dialogue',
    'symbolic',
  ].includes(String(value));
}

export function isPreviewDocument(value: unknown): value is PreviewDocument {
  if (!isRecord(value) || typeof value.kind !== 'string') return false;
  if (value.kind === 'symbolic') {
    return (
      isPreviewTarget(value.target) &&
      typeof value.label === 'string' &&
      (value.revision === undefined || typeof value.revision === 'string')
    );
  }
  if (
    ![
      'shader-preview',
      'material-preview',
      'layout-preview',
      'room-preview',
      'stage-preview',
      'model-preview',
      'composition-preview',
      'text-style-preview',
      'scene-preview',
      'character-preview',
      'dialogue-preview',
    ].includes(value.kind)
  ) {
    return false;
  }
  if (
    typeof value.recordId !== 'string' ||
    typeof value.revision !== 'string' ||
    !isRecord(value.data)
  ) {
    return false;
  }
  return hasCurrentLegacyPreviewSchema(value as DataPreviewDocument);
}

function isPreviewDiagnosticMessage(value: unknown): value is PreviewDiagnosticMessage {
  if (!isRecord(value)) return false;
  return (
    ['info', 'warning', 'error'].includes(String(value.severity)) &&
    typeof value.message === 'string' &&
    (value.path === undefined || typeof value.path === 'string') &&
    (value.target === undefined || isPreviewTarget(value.target))
  );
}

function isPreviewStateSnapshot(value: unknown): value is PreviewStateSnapshot {
  if (!isRecord(value)) return false;
  return (
    (value.mode === undefined || isPreviewMode(value.mode)) &&
    (value.target === undefined || isPreviewTarget(value.target)) &&
    typeof value.ready === 'boolean' &&
    (value.detail === undefined || isRecord(value.detail))
  );
}

function isEnginePreviewSettings(value: unknown): value is EnginePreviewSettings {
  if (!isRecord(value)) return false;
  return (
    (value.showFpsCounter === undefined || typeof value.showFpsCounter === 'boolean') &&
    (value.fpsCap === undefined ||
      (typeof value.fpsCap === 'number' &&
        Number.isFinite(value.fpsCap) &&
        value.fpsCap >= 0 &&
        value.fpsCap <= 1000)) &&
    (value.rmluiRasterSnap === undefined ||
      RMLUI_RASTER_SNAP_MODES.includes(value.rmluiRasterSnap as RmlUiRasterSnapMode)) &&
    (value.assetMemoryPolicy === undefined ||
      isEnginePreviewAssetMemoryPolicy(value.assetMemoryPolicy))
  );
}

function isEnginePreviewAssetMemoryPolicy(value: unknown): value is EnginePreviewAssetMemoryPolicy {
  if (!isRecord(value)) return false;
  const positiveSafeInteger = (candidate: unknown) =>
    typeof candidate === 'number' && Number.isSafeInteger(candidate) && candidate > 0;
  const nonNegativeSafeInteger = (candidate: unknown) =>
    typeof candidate === 'number' && Number.isSafeInteger(candidate) && candidate >= 0;
  return (
    ENGINE_PREVIEW_ASSET_MEMORY_TARGETS.includes(value.target as EnginePreviewAssetMemoryTarget) &&
    ENGINE_PREVIEW_ASSET_MEMORY_PRESETS.includes(
      value.preset as EnginePreviewAssetMemoryPolicy['preset'],
    ) &&
    positiveSafeInteger(value.preparedCpuBytes) &&
    positiveSafeInteger(value.gpuBytes) &&
    positiveSafeInteger(value.audioBytes) &&
    positiveSafeInteger(value.temporaryBytes) &&
    (value.temporaryBytes as number) >= 1024 * 1024 &&
    nonNegativeSafeInteger(value.warmPreparedCpuBytes) &&
    (value.warmPreparedCpuBytes as number) <= (value.preparedCpuBytes as number) &&
    nonNegativeSafeInteger(value.warmGpuBytes) &&
    (value.warmGpuBytes as number) <= (value.gpuBytes as number) &&
    nonNegativeSafeInteger(value.warmAudioBytes) &&
    (value.warmAudioBytes as number) <= (value.audioBytes as number)
  );
}

function isRuntimeDebugEntityRef(value: unknown): value is RuntimeDebugEntityRef {
  if (!isRecord(value)) return false;
  return (
    typeof value.type === 'string' &&
    typeof value.id === 'string' &&
    (value.collection === undefined || typeof value.collection === 'string') &&
    (value.label === undefined || typeof value.label === 'string')
  );
}

function isRuntimeDebugWaitingState(value: unknown): value is RuntimeDebugWaitingState {
  if (!isRecord(value)) return false;
  return (
    [
      'unloaded',
      'none',
      'continue',
      'choice',
      'navigation',
      'action',
      'title',
      'paused',
      'error',
      'unknown',
    ].includes(String(value.kind)) &&
    typeof value.canContinue === 'boolean' &&
    (value.reason === undefined || typeof value.reason === 'string')
  );
}

function isRuntimeDebugVariableSnapshot(value: unknown): value is RuntimeDebugVariableSnapshot {
  if (!isRecord(value)) return false;
  return (
    typeof value.id === 'string' &&
    typeof value.label === 'string' &&
    typeof value.type === 'string' &&
    'value' in value &&
    (value.dirty === undefined || typeof value.dirty === 'boolean') &&
    (value.overridden === undefined || typeof value.overridden === 'boolean')
  );
}

function isRuntimeDebugInventoryItemSnapshot(
  value: unknown,
): value is RuntimeDebugInventoryItemSnapshot {
  if (!isRecord(value)) return false;
  return (
    typeof value.id === 'string' &&
    typeof value.label === 'string' &&
    (value.selected === undefined || typeof value.selected === 'boolean') &&
    (value.enabled === undefined || typeof value.enabled === 'boolean') &&
    (value.location === undefined || isRuntimeDebugEntityRef(value.location))
  );
}

function isRuntimeDebugChoiceSnapshot(value: unknown): value is RuntimeDebugChoiceSnapshot {
  if (!isRecord(value)) return false;
  return (
    (value.kind === 'dialogue' || value.kind === 'scene') &&
    typeof value.id === 'string' &&
    value.id.length > 0 &&
    typeof value.label === 'string' &&
    typeof value.enabled === 'boolean'
  );
}

function isRuntimeDebugNavigationSnapshot(value: unknown): value is RuntimeDebugNavigationSnapshot {
  if (!isRecord(value)) return false;
  return (
    typeof value.exitId === 'string' &&
    value.exitId.length > 0 &&
    typeof value.direction === 'number' &&
    Number.isInteger(value.direction) &&
    typeof value.label === 'string' &&
    typeof value.enabled === 'boolean'
  );
}

function isRuntimeDebugActionSnapshot(value: unknown): value is RuntimeDebugActionSnapshot {
  if (!isRecord(value)) return false;
  return (
    typeof value.verbId === 'string' &&
    typeof value.label === 'string' &&
    Array.isArray(value.bindingOrder) &&
    value.bindingOrder.every((slotId) => typeof slotId === 'string' && slotId.length > 0) &&
    typeof value.selectedCount === 'number' &&
    Number.isInteger(value.selectedCount) &&
    (value.rank === undefined ||
      (typeof value.rank === 'number' && Number.isInteger(value.rank))) &&
    (value.primary === undefined || typeof value.primary === 'boolean') &&
    typeof value.enabled === 'boolean' &&
    (value.reason === undefined || typeof value.reason === 'string')
  );
}

function isRuntimeDebugVerbOfferSnapshot(value: unknown): value is RuntimeDebugVerbOfferSnapshot {
  if (!isRecord(value)) return false;
  return (
    typeof value.verbId === 'string' &&
    value.verbId.length > 0 &&
    typeof value.slotId === 'string' &&
    value.slotId.length > 0 &&
    typeof value.label === 'string' &&
    Array.isArray(value.bindingOrder) &&
    value.bindingOrder.every((slotId) => typeof slotId === 'string' && slotId.length > 0) &&
    typeof value.rank === 'number' &&
    Number.isInteger(value.rank) &&
    typeof value.primary === 'boolean'
  );
}

function isPreviewInteractionSubject(value: unknown): value is PreviewInteractionSubject {
  if (!isRecord(value)) return false;
  if (value.kind === 'character' || value.kind === 'interactable')
    return typeof value.id === 'string' && value.id.length > 0 && Object.keys(value).length === 2;
  return (
    value.kind === 'feature' &&
    (value.ownerKind === 'room' || value.ownerKind === 'interactable') &&
    typeof value.ownerId === 'string' &&
    value.ownerId.length > 0 &&
    typeof value.featureId === 'string' &&
    value.featureId.length > 0 &&
    Object.keys(value).length === 4
  );
}

function isPreviewClickableTarget(value: unknown): value is PreviewClickableTarget {
  if (!isRecord(value) || typeof value.label !== 'string') return false;
  return value.kind === 'subject'
    ? isPreviewInteractionSubject(value.subject)
    : value.kind === 'exit' && typeof value.exitId === 'string' && value.exitId.length > 0;
}

function isRuntimeDebugAvailableInputsSnapshot(
  value: unknown,
): value is RuntimeDebugAvailableInputsSnapshot {
  if (!isRecord(value)) return false;
  return (
    typeof value.continue === 'boolean' &&
    Array.isArray(value.choices) &&
    value.choices.every(isRuntimeDebugChoiceSnapshot) &&
    Array.isArray(value.navigation) &&
    value.navigation.every(isRuntimeDebugNavigationSnapshot) &&
    Array.isArray(value.actions) &&
    value.actions.every(isRuntimeDebugActionSnapshot) &&
    Array.isArray(value.verbOffers) &&
    value.verbOffers.every(isRuntimeDebugVerbOfferSnapshot) &&
    typeof value.verbMenuOpen === 'boolean' &&
    Array.isArray(value.selectedSubjects) &&
    value.selectedSubjects.every(isPreviewInteractionSubject) &&
    Array.isArray(value.clickableTargets) &&
    value.clickableTargets.every(isPreviewClickableTarget)
  );
}

function isRuntimeDebugDiagnosticSnapshot(value: unknown): value is RuntimeDebugDiagnosticSnapshot {
  if (!isRecord(value)) return false;
  return (
    ['info', 'warning', 'error'].includes(String(value.severity)) &&
    typeof value.message === 'string' &&
    (value.category === undefined || typeof value.category === 'string') &&
    (value.path === undefined || typeof value.path === 'string') &&
    (value.source === undefined || isRuntimeDebugEntityRef(value.source)) &&
    (value.scriptContext === undefined || typeof value.scriptContext === 'string') &&
    (value.hookContext === undefined || typeof value.hookContext === 'string') &&
    (value.luaTraceback === undefined || typeof value.luaTraceback === 'string')
  );
}

function isNonnegativeInteger(value: unknown): value is number {
  return typeof value === 'number' && Number.isInteger(value) && value >= 0;
}

function isRuntimeDebugGameplayInstanceSnapshot(
  value: unknown,
): value is RuntimeDebugGameplayInstanceSnapshot {
  if (!isRecord(value)) return false;
  return (
    ['room', 'character', 'interactable'].includes(String(value.kind)) &&
    typeof value.id === 'string' &&
    value.id.length > 0 &&
    typeof value.declared === 'boolean' &&
    ['declared', 'archetype', 'compiled-definition', 'clone'].includes(String(value.provenance)) &&
    (value.archetype === null || typeof value.archetype === 'string') &&
    (value.source === null || typeof value.source === 'string')
  );
}

function isRuntimeDebugPublicationSnapshot(
  value: unknown,
): value is RuntimeDebugPublicationSnapshot {
  if (!isRecord(value)) return false;
  return (
    isNonnegativeInteger(value.revision) &&
    isNonnegativeInteger(value.presentationRevision) &&
    isNonnegativeInteger(value.observationCount) &&
    isNonnegativeInteger(value.actorCount) &&
    isNonnegativeInteger(value.interactableCount) &&
    isNonnegativeInteger(value.propCount) &&
    isNonnegativeInteger(value.environmentCount) &&
    isNonnegativeInteger(value.layoutCount) &&
    isNonnegativeInteger(value.desiredAudioCount) &&
    Array.isArray(value.gameplayInstances) &&
    value.gameplayInstances.every(isRuntimeDebugGameplayInstanceSnapshot)
  );
}

function isExpressionWeight(value: unknown): value is number {
  return typeof value === 'number' && value >= 0 && value <= 1;
}

function isRuntimeDebugDialogueStagePresentationSnapshot(
  value: unknown,
): value is RuntimeDebugDialogueStagePresentationSnapshot {
  if (!isRecord(value) || !isRecord(value.offset)) return false;
  return (
    typeof value.characterId === 'string' &&
    value.characterId.length > 0 &&
    typeof value.profileId === 'string' &&
    value.profileId.length > 0 &&
    typeof value.poseId === 'string' &&
    value.poseId.length > 0 &&
    typeof value.expressionId === 'string' &&
    value.expressionId.length > 0 &&
    (value.appearanceId === null || typeof value.appearanceId === 'string') &&
    isNonnegativeInteger(value.position) &&
    value.position <= 3 &&
    typeof value.offset.x === 'number' &&
    Number.isFinite(value.offset.x) &&
    typeof value.offset.y === 'number' &&
    Number.isFinite(value.offset.y) &&
    typeof value.scale === 'number' &&
    Number.isFinite(value.scale) &&
    typeof value.visible === 'boolean' &&
    isExpressionWeight(value.weight)
  );
}

function isRuntimeDebugDialogueStageSlotSnapshot(
  value: unknown,
): value is RuntimeDebugDialogueStageSlotSnapshot {
  if (!isRecord(value)) return false;
  return (
    typeof value.id === 'string' &&
    value.id.length > 0 &&
    typeof value.speakerSync === 'boolean' &&
    typeof value.speaking === 'boolean' &&
    (value.presentation === null ||
      isRuntimeDebugDialogueStagePresentationSnapshot(value.presentation))
  );
}

function isRuntimeDebugDialogueMediaContentSnapshot(
  value: unknown,
): value is RuntimeDebugDialogueMediaContentSnapshot {
  if (!isRecord(value)) return false;
  if (value.kind === 'image') return typeof value.assetId === 'string' && value.assetId.length > 0;
  if (value.kind !== 'character') return false;
  return (
    typeof value.characterId === 'string' &&
    value.characterId.length > 0 &&
    typeof value.profileId === 'string' &&
    value.profileId.length > 0 &&
    typeof value.poseId === 'string' &&
    value.poseId.length > 0 &&
    typeof value.expressionId === 'string' &&
    value.expressionId.length > 0 &&
    (value.appearanceId === null || typeof value.appearanceId === 'string') &&
    isExpressionWeight(value.weight)
  );
}

function isRuntimeDebugDialogueMediaSlotSnapshot(
  value: unknown,
): value is RuntimeDebugDialogueMediaSlotSnapshot {
  if (!isRecord(value)) return false;
  return (
    typeof value.id === 'string' &&
    value.id.length > 0 &&
    typeof value.visible === 'boolean' &&
    (value.content === null || isRuntimeDebugDialogueMediaContentSnapshot(value.content))
  );
}

function isRuntimeDebugDialoguePresentationSnapshot(
  value: unknown,
): value is RuntimeDebugDialoguePresentationSnapshot {
  return (
    isRecord(value) &&
    Array.isArray(value.stageSlots) &&
    value.stageSlots.every(isRuntimeDebugDialogueStageSlotSnapshot) &&
    Array.isArray(value.mediaSlots) &&
    value.mediaSlots.every(isRuntimeDebugDialogueMediaSlotSnapshot)
  );
}

function isRuntimeDebugCheckpointReadinessReason(
  value: unknown,
): value is RuntimeDebugCheckpointReadinessReason {
  return (
    isNonnegativeInteger(value) &&
    value >= RuntimeDebugCheckpointReadinessReason.RuntimeTransactionActive &&
    value <= RuntimeDebugCheckpointReadinessReason.SaveEncodingFailed
  );
}

function isRuntimeDebugCheckpointIssueSnapshot(
  value: unknown,
): value is RuntimeDebugCheckpointIssueSnapshot {
  return (
    isRecord(value) &&
    Object.keys(value).every((key) => ['reason', 'code', 'message', 'hasBarrier'].includes(key)) &&
    isRuntimeDebugCheckpointReadinessReason(value.reason) &&
    typeof value.code === 'string' &&
    typeof value.message === 'string' &&
    typeof value.hasBarrier === 'boolean'
  );
}

function isRuntimeDebugRetainedCheckpointSnapshot(
  value: unknown,
): value is RuntimeDebugRetainedCheckpointSnapshot {
  return (
    isRecord(value) &&
    Object.keys(value).every((key) =>
      [
        'revision',
        'saveFileFormatVersion',
        'project',
        'projectVersion',
        'saveContract',
        'playTimeMs',
      ].includes(key),
    ) &&
    isNonnegativeInteger(value.revision) &&
    isNonnegativeInteger(value.saveFileFormatVersion) &&
    typeof value.project === 'string' &&
    typeof value.projectVersion === 'string' &&
    typeof value.saveContract === 'string' &&
    isNonnegativeInteger(value.playTimeMs)
  );
}

function isRuntimeDebugReconstructibleActivitySnapshot(
  value: unknown,
): value is RuntimeDebugReconstructibleActivitySnapshot {
  return (
    isRecord(value) &&
    Object.keys(value).every((key) =>
      ['snapshotRevision', 'actorIdleCount', 'environmentLoopCount', 'desiredAudioCount'].includes(
        key,
      ),
    ) &&
    isNonnegativeInteger(value.snapshotRevision) &&
    isNonnegativeInteger(value.actorIdleCount) &&
    isNonnegativeInteger(value.environmentLoopCount) &&
    isNonnegativeInteger(value.desiredAudioCount)
  );
}

function isRuntimeDebugCheckpointReplayDistanceSnapshot(
  value: unknown,
): value is RuntimeDebugCheckpointReplayDistanceSnapshot {
  return (
    isRecord(value) &&
    Object.keys(value).every((key) =>
      ['structuralGenerations', 'timeGenerations', 'playTimeMs'].includes(key),
    ) &&
    isNonnegativeInteger(value.structuralGenerations) &&
    isNonnegativeInteger(value.timeGenerations) &&
    isNonnegativeInteger(value.playTimeMs)
  );
}

export function isRuntimeDebugCheckpointSnapshot(
  value: unknown,
): value is RuntimeDebugCheckpointSnapshot {
  if (!isRecord(value)) return false;
  const allowedKeys = new Set([
    'readinessRevision',
    'canCapture',
    'issues',
    'presentationStatusRevision',
    'activeBarrierCount',
    'reconstructibleActivity',
    'retained',
    'replayDistance',
    'thumbnailAvailable',
    'thumbnailCapturePending',
  ]);
  return (
    Object.keys(value).length === allowedKeys.size &&
    Object.keys(value).every((key) => allowedKeys.has(key)) &&
    isNonnegativeInteger(value.readinessRevision) &&
    typeof value.canCapture === 'boolean' &&
    Array.isArray(value.issues) &&
    value.issues.every(isRuntimeDebugCheckpointIssueSnapshot) &&
    isNonnegativeInteger(value.presentationStatusRevision) &&
    isNonnegativeInteger(value.activeBarrierCount) &&
    (value.reconstructibleActivity === null ||
      isRuntimeDebugReconstructibleActivitySnapshot(value.reconstructibleActivity)) &&
    (value.retained === null || isRuntimeDebugRetainedCheckpointSnapshot(value.retained)) &&
    isRuntimeDebugCheckpointReplayDistanceSnapshot(value.replayDistance) &&
    typeof value.thumbnailAvailable === 'boolean' &&
    typeof value.thumbnailCapturePending === 'boolean'
  );
}

function isRuntimeDebugSaveSnapshot(value: unknown): value is RuntimeDebugSaveSnapshot {
  return (
    isRecord(value) && (Object.keys(value).length === 0 || isRuntimeDebugCheckpointSnapshot(value))
  );
}

export function isRuntimeDebugSnapshot(value: unknown): value is RuntimeDebugSnapshot {
  if (!isRecord(value)) return false;
  const allowedKeys = new Set([
    'requestId',
    'loaded',
    'running',
    'shellMode',
    'runtimeMode',
    'gameplayPaused',
    'entrypoint',
    'currentEntity',
    'currentRoomId',
    'currentMapId',
    'currentDialogueId',
    'waiting',
    'availableInputs',
    'variables',
    'inventory',
    'selectedSubjects',
    'diagnostics',
    'dialoguePresentation',
    'saveSnapshot',
    'publication',
    'deferredVideoWait',
    'simulatedVideos',
  ]);
  return (
    Object.keys(value).every((key) => allowedKeys.has(key)) &&
    (value.requestId === undefined || typeof value.requestId === 'string') &&
    typeof value.loaded === 'boolean' &&
    typeof value.running === 'boolean' &&
    (value.shellMode === undefined || typeof value.shellMode === 'string') &&
    (value.runtimeMode === undefined || typeof value.runtimeMode === 'string') &&
    (value.gameplayPaused === undefined || typeof value.gameplayPaused === 'boolean') &&
    (value.entrypoint === undefined || isRuntimeDebugEntityRef(value.entrypoint)) &&
    (value.currentEntity === undefined || isRuntimeDebugEntityRef(value.currentEntity)) &&
    (value.currentRoomId === undefined || typeof value.currentRoomId === 'string') &&
    (value.currentMapId === undefined || typeof value.currentMapId === 'string') &&
    (value.currentDialogueId === undefined || typeof value.currentDialogueId === 'string') &&
    isRuntimeDebugWaitingState(value.waiting) &&
    isRuntimeDebugAvailableInputsSnapshot(value.availableInputs) &&
    Array.isArray(value.variables) &&
    value.variables.every(isRuntimeDebugVariableSnapshot) &&
    Array.isArray(value.inventory) &&
    value.inventory.every(isRuntimeDebugInventoryItemSnapshot) &&
    Array.isArray(value.selectedSubjects) &&
    value.selectedSubjects.every(isPreviewInteractionSubject) &&
    Array.isArray(value.diagnostics) &&
    value.diagnostics.every(isRuntimeDebugDiagnosticSnapshot) &&
    isRuntimeDebugDialoguePresentationSnapshot(value.dialoguePresentation) &&
    isRuntimeDebugSaveSnapshot(value.saveSnapshot) &&
    isRuntimeDebugPublicationSnapshot(value.publication) &&
    (value.deferredVideoWait === undefined ||
      (isRecord(value.deferredVideoWait) &&
        Object.keys(value.deferredVideoWait).every((key) =>
          ['sessionGeneration', 'waitGeneration', 'assetIds'].includes(key),
        ) &&
        isCanonicalUnsignedDecimal(value.deferredVideoWait.sessionGeneration) &&
        isCanonicalUnsignedDecimal(value.deferredVideoWait.waitGeneration) &&
        Array.isArray(value.deferredVideoWait.assetIds) &&
        value.deferredVideoWait.assetIds.length > 0 &&
        value.deferredVideoWait.assetIds.every((id) => typeof id === 'string' && id.length > 0))) &&
    (value.simulatedVideos === undefined ||
      (Array.isArray(value.simulatedVideos) &&
        value.simulatedVideos.every((id) => typeof id === 'string' && id.length > 0)))
  );
}

export function isDevtoolsSnapshot(value: unknown): value is DevtoolsSnapshot {
  if (
    !isRecord(value) ||
    !isRecord(value.host) ||
    !isRecord(value.input) ||
    !Array.isArray(value.rmlui) ||
    !isRecord(value.rmluiDebugger) ||
    typeof value.rmluiDebugger.available !== 'boolean' ||
    typeof value.rmluiDebugger.visible !== 'boolean' ||
    typeof value.rmluiDebugger.context !== 'string' ||
    !Object.keys(value.rmluiDebugger).every((key) =>
      ['available', 'visible', 'context'].includes(key),
    ) ||
    !isRecord(value.stage) ||
    !isRecord(value.tooling)
  )
    return false;
  if (
    !Object.keys(value).every((key) =>
      ['host', 'input', 'rmlui', 'rmluiDebugger', 'stage', 'tooling', 'runtime'].includes(key),
    )
  )
    return false;
  if (
    !Object.keys(value.host).every((key) =>
      [
        'platform',
        'renderer',
        'gpu',
        'videoHardware',
        'videoOccurrences',
        'hostGeneration',
        'surface',
      ].includes(key),
    )
  )
    return false;
  const { gpu, videoHardware, videoOccurrences } = value.host;
  if (
    !isRecord(gpu) ||
    typeof gpu.vendor !== 'string' ||
    typeof gpu.device !== 'string' ||
    !['hardware', 'software', 'unknown'].includes(gpu.acceleration as string) ||
    !Object.keys(gpu).every((key) => ['vendor', 'device', 'acceleration'].includes(key)) ||
    !isRecord(videoHardware) ||
    typeof videoHardware.backend !== 'string' ||
    typeof videoHardware.reason !== 'string' ||
    !['not-probed', 'unconfirmed', 'unavailable', 'confirmed', 'browser-managed'].includes(
      videoHardware.status as string,
    ) ||
    !Object.keys(videoHardware).every((key) => ['backend', 'status', 'reason'].includes(key)) ||
    !Array.isArray(videoOccurrences) ||
    !videoOccurrences.every(
      (entry) =>
        isRecord(entry) &&
        typeof entry.identity === 'string' &&
        typeof entry.backend === 'string' &&
        typeof entry.fallbackReason === 'string' &&
        ['hardware', 'software', 'pending', 'browser-managed', 'unknown'].includes(
          entry.mode as string,
        ) &&
        Object.keys(entry).every((key) =>
          ['identity', 'backend', 'mode', 'fallbackReason'].includes(key),
        ),
    )
  )
    return false;
  if (!isRecord(value.host.surface)) return false;
  const surface = value.host.surface;
  if (
    !Object.keys(surface).every((key) =>
      [
        'logicalWidth',
        'logicalHeight',
        'framebufferWidth',
        'framebufferHeight',
        'framebufferScaleX',
        'framebufferScaleY',
      ].includes(key),
    )
  )
    return false;
  if (
    !Object.keys(value.tooling).every((key) =>
      [
        'previewRunning',
        'renderPerfLogging',
        'nativeDebugUiAvailable',
        'nativeDebugUiEnabled',
      ].includes(key),
    )
  )
    return false;
  const positiveInteger = (entry: unknown) =>
    typeof entry === 'number' && Number.isSafeInteger(entry) && entry > 0;
  const positiveNumber = (entry: unknown) =>
    typeof entry === 'number' && Number.isFinite(entry) && entry > 0;
  const finiteNumber = (entry: unknown) => typeof entry === 'number' && Number.isFinite(entry);
  const nullableFiniteNumber = (entry: unknown) => entry === null || finiteNumber(entry);
  const nullableInteger = (entry: unknown) =>
    entry === null || (typeof entry === 'number' && Number.isSafeInteger(entry));
  const nullableString = (entry: unknown) => entry === null || typeof entry === 'string';
  const rmluiElement = (entry: unknown) =>
    entry === null ||
    (isRecord(entry) &&
      typeof entry.documentId === 'string' &&
      typeof entry.tag === 'string' &&
      typeof entry.id === 'string' &&
      typeof entry.classes === 'string' &&
      typeof entry.pointerEvents === 'string');
  const rmluiValid = value.rmlui.every(
    (context) =>
      isRecord(context) &&
      typeof context.name === 'string' &&
      typeof context.label === 'string' &&
      typeof context.lifecycleIdentity === 'string' &&
      typeof context.plane === 'string' &&
      typeof context.clock === 'string' &&
      typeof context.inputMode === 'string' &&
      typeof context.owner === 'string' &&
      typeof context.scaleDomain === 'string' &&
      typeof context.compositionGroup === 'number' &&
      Number.isSafeInteger(context.compositionGroup) &&
      context.compositionGroup >= 0 &&
      typeof context.compatibilityGroup === 'number' &&
      Number.isSafeInteger(context.compatibilityGroup) &&
      context.compatibilityGroup >= 0 &&
      typeof context.width === 'number' &&
      Number.isSafeInteger(context.width) &&
      context.width >= 0 &&
      typeof context.height === 'number' &&
      Number.isSafeInteger(context.height) &&
      context.height >= 0 &&
      typeof context.mediaQueryWidth === 'number' &&
      Number.isSafeInteger(context.mediaQueryWidth) &&
      context.mediaQueryWidth >= 0 &&
      typeof context.mediaQueryHeight === 'number' &&
      Number.isSafeInteger(context.mediaQueryHeight) &&
      context.mediaQueryHeight >= 0 &&
      positiveNumber(context.requestedUiScale) &&
      positiveNumber(context.textScaleFactor) &&
      positiveNumber(context.referenceToContextScaleX) &&
      positiveNumber(context.referenceToContextScaleY) &&
      positiveNumber(context.uiRasterScaleX) &&
      positiveNumber(context.uiRasterScaleY) &&
      positiveNumber(context.fontRasterScale) &&
      typeof context.hasInspectableDocuments === 'boolean' &&
      typeof context.mouseInteracting === 'boolean' &&
      typeof context.recentEventProcessed === 'boolean' &&
      typeof context.recentEventConsumed === 'boolean' &&
      rmluiElement(context.hover) &&
      rmluiElement(context.focus),
  );
  const hotspotsValid =
    Array.isArray(value.stage.hotspots) &&
    value.stage.hotspots.every(
      (hotspot) =>
        isRecord(hotspot) &&
        typeof hotspot.identity === 'string' &&
        typeof hotspot.label === 'string' &&
        typeof hotspot.conditionEligible === 'boolean' &&
        typeof hotspot.targetAvailable === 'boolean' &&
        typeof hotspot.target === 'string' &&
        typeof hotspot.highlight === 'string' &&
        nullableString(hotspot.cursor) &&
        typeof hotspot.preparedHitTarget === 'boolean' &&
        nullableInteger(hotspot.hitTestOrder) &&
        nullableInteger(hotspot.inputOrder) &&
        typeof hotspot.hitShape === 'string' &&
        nullableFiniteNumber(hotspot.hitShapeX) &&
        nullableFiniteNumber(hotspot.hitShapeY) &&
        nullableFiniteNumber(hotspot.hitShapeWidth) &&
        nullableFiniteNumber(hotspot.hitShapeHeight) &&
        nullableFiniteNumber(hotspot.hitBoundsX) &&
        nullableFiniteNumber(hotspot.hitBoundsY) &&
        nullableFiniteNumber(hotspot.hitBoundsWidth) &&
        nullableFiniteNumber(hotspot.hitBoundsHeight) &&
        typeof hotspot.underPointer === 'boolean' &&
        typeof hotspot.hovered === 'boolean' &&
        typeof hotspot.pressed === 'boolean',
    );
  const nonempty = (entry: unknown): entry is string =>
    typeof entry === 'string' && entry.length > 0;
  const sequence = (entry: unknown): entry is string =>
    typeof entry === 'string' &&
    /^[1-9][0-9]{0,19}$/.test(entry) &&
    (entry.length < 20 || entry <= '18446744073709551615');
  const path = (entry: unknown) =>
    Array.isArray(entry) && entry.length > 0 && entry.every(nonempty);
  const vector = (entry: unknown, size: number): entry is number[] =>
    Array.isArray(entry) && entry.length === size && entry.every(finiteNumber);
  const exact = (entry: Record<string, unknown>, keys: string[]) =>
    Object.keys(entry).length === keys.length && keys.every((key) => Object.hasOwn(entry, key));
  const stage = value.stage;
  if (
    !exact(stage, [
      'referenceX',
      'referenceY',
      'pointerValid',
      'captureActive',
      'underPointer',
      'hovered',
      'pressed',
      'hotspots',
      'nodes',
      'outputs',
      'hit',
      'controllerMode',
    ]) ||
    ![null, 'neutral', 'live-play', 'live-paused'].includes(stage.controllerMode as string | null)
  )
    return false;
  const occurrences = new Set<string>();
  if (!Array.isArray(stage.nodes)) return false;
  for (const node of stage.nodes) {
    if (
      !isRecord(node) ||
      !exact(node, [
        'key',
        'authored',
        'occurrence',
        'parent',
        'visible',
        'attachments',
        'transient',
        'controllerState',
        'controllerFault',
      ]) ||
      !sequence(node.occurrence) ||
      occurrences.has(node.occurrence) ||
      !(node.parent === null || (sequence(node.parent) && occurrences.has(node.parent))) ||
      typeof node.visible !== 'boolean' ||
      typeof node.transient !== 'boolean' ||
      ![null, 'neutral', 'unmounted', 'mounted', 'settled', 'faulted'].includes(
        node.controllerState as string | null,
      ) ||
      !nullableString(node.controllerFault) ||
      (node.controllerState === 'faulted'
        ? !nonempty(node.controllerFault)
        : node.controllerFault !== null) ||
      (node.controllerState !== null && stage.controllerMode === null) ||
      (stage.controllerMode === 'neutral' &&
        (node.transient ||
          (node.controllerState !== null && node.controllerState !== 'neutral'))) ||
      !Array.isArray(node.attachments) ||
      (node.controllerState !== null && !node.attachments.includes('controller')) ||
      !node.attachments.every((attachment) =>
        [
          'visual',
          'mesh',
          'camera',
          'input-region',
          'layout-surface',
          'text',
          'controller',
        ].includes(attachment),
      ) ||
      !isRecord(node.key) ||
      !exact(node.key, ['owner', 'slot', 'compositionInstances', 'terminal']) ||
      !nonempty(node.key.slot) ||
      !Array.isArray(node.key.compositionInstances) ||
      !node.key.compositionInstances.every(path) ||
      !path(node.key.terminal) ||
      !isRecord(node.key.owner) ||
      !exact(node.key.owner, ['kind', 'id', 'instance']) ||
      ![
        'scene',
        'dialogue',
        'current-room',
        'room',
        'session',
        'shell',
        'continuous-stage',
      ].includes(node.key.owner.kind as string) ||
      !(['session', 'shell'].includes(node.key.owner.kind as string)
        ? node.key.owner.id === null
        : nonempty(node.key.owner.id)) ||
      !(['room', 'continuous-stage'].includes(node.key.owner.kind as string)
        ? node.key.owner.instance === null
        : sequence(node.key.owner.instance)) ||
      !isRecord(node.authored) ||
      !exact(node.authored, ['kind', 'record', 'path']) ||
      !['stage', 'composition'].includes(node.authored.kind as string) ||
      !nonempty(node.authored.record) ||
      !path(node.authored.path)
    )
      return false;
    occurrences.add(node.occurrence);
  }
  if (
    !Array.isArray(stage.outputs) ||
    !stage.outputs.every(
      (output) =>
        isRecord(output) &&
        exact(output, [
          'camera',
          'viewport',
          'surface',
          'projection',
          'admitsInput',
          'transforms',
        ]) &&
        sequence(output.camera) &&
        occurrences.has(output.camera) &&
        vector(output.viewport, 4) &&
        output.viewport[2] > 0 &&
        output.viewport[3] > 0 &&
        (output.surface === null || nonempty(output.surface)) &&
        ['canvas', 'orthographic', 'perspective'].includes(output.projection as string) &&
        typeof output.admitsInput === 'boolean' &&
        Array.isArray(output.transforms) &&
        output.transforms.every(
          (transform) =>
            isRecord(transform) &&
            exact(transform, ['occurrence', 'world']) &&
            sequence(transform.occurrence) &&
            occurrences.has(transform.occurrence) &&
            vector(transform.world, 16),
        ),
    )
  )
    return false;
  const hit = stage.hit;
  if (
    hit !== null &&
    !(
      isRecord(hit) &&
      exact(hit, [
        'node',
        'region',
        'localPosition',
        'worldPosition',
        'rayDistance',
        'uv',
        'surfaceNormal',
      ]) &&
      sequence(hit.node) &&
      occurrences.has(hit.node) &&
      nonempty(hit.region) &&
      vector(hit.localPosition, 3) &&
      vector(hit.worldPosition, 3) &&
      (hit.rayDistance === null ||
        (finiteNumber(hit.rayDistance) && (hit.rayDistance as number) >= 0)) &&
      (hit.uv === null || vector(hit.uv, 2)) &&
      (hit.surfaceNormal === null || vector(hit.surfaceNormal, 3))
    )
  )
    return false;
  return (
    typeof value.host.platform === 'string' &&
    value.host.platform.length > 0 &&
    typeof value.host.renderer === 'string' &&
    value.host.renderer.length > 0 &&
    (value.host.hostGeneration === null || positiveInteger(value.host.hostGeneration)) &&
    positiveInteger(surface.logicalWidth) &&
    positiveInteger(surface.logicalHeight) &&
    positiveInteger(surface.framebufferWidth) &&
    positiveInteger(surface.framebufferHeight) &&
    positiveNumber(surface.framebufferScaleX) &&
    positiveNumber(surface.framebufferScaleY) &&
    finiteNumber(value.input.referenceX) &&
    finiteNumber(value.input.referenceY) &&
    typeof value.input.pointerValid === 'boolean' &&
    typeof value.input.lastEvent === 'string' &&
    typeof value.input.debugProcessed === 'boolean' &&
    typeof value.input.debugConsumed === 'boolean' &&
    typeof value.input.runtimeUiProcessed === 'boolean' &&
    typeof value.input.runtimeUiConsumed === 'boolean' &&
    typeof value.input.runtimeUiWantsPointer === 'boolean' &&
    typeof value.input.gameplayEvent === 'boolean' &&
    typeof value.input.gameplayAdmitted === 'boolean' &&
    typeof value.input.gameplayBlockReason === 'string' &&
    nullableString(value.input.governingLayout) &&
    typeof value.input.governingLayoutMode === 'string' &&
    rmluiValid &&
    finiteNumber(stage.referenceX) &&
    finiteNumber(stage.referenceY) &&
    typeof stage.pointerValid === 'boolean' &&
    typeof stage.captureActive === 'boolean' &&
    nullableString(stage.underPointer) &&
    nullableString(stage.hovered) &&
    nullableString(stage.pressed) &&
    hotspotsValid &&
    typeof value.tooling.previewRunning === 'boolean' &&
    typeof value.tooling.renderPerfLogging === 'boolean' &&
    typeof value.tooling.nativeDebugUiAvailable === 'boolean' &&
    typeof value.tooling.nativeDebugUiEnabled === 'boolean' &&
    (value.runtime === null || isRuntimeDebugSnapshot(value.runtime))
  );
}

function isDevtoolsSpatialHit(value: unknown): value is DevtoolsSpatialHit {
  const vector = (entry: unknown, size: number) =>
    Array.isArray(entry) &&
    entry.length === size &&
    entry.every((component) => typeof component === 'number' && Number.isFinite(component));
  return (
    isRecord(value) &&
    Object.keys(value).length === 7 &&
    isCanonicalUnsignedDecimal(value.node) &&
    value.node !== '0' &&
    typeof value.region === 'string' &&
    value.region.length > 0 &&
    vector(value.localPosition, 3) &&
    vector(value.worldPosition, 3) &&
    (value.rayDistance === null ||
      (typeof value.rayDistance === 'number' &&
        Number.isFinite(value.rayDistance) &&
        value.rayDistance >= 0)) &&
    (value.uv === null || vector(value.uv, 2)) &&
    (value.surfaceNormal === null || vector(value.surfaceNormal, 3))
  );
}

function isDevtoolsTraceElementRef(value: unknown): value is DevtoolsTraceElementRef {
  return (
    isRecord(value) &&
    typeof value.context === 'string' &&
    typeof value.documentId === 'string' &&
    typeof value.tag === 'string' &&
    typeof value.id === 'string' &&
    typeof value.classes === 'string' &&
    typeof value.pointerEvents === 'string'
  );
}

export function isDevtoolsTraceDelta(value: unknown): value is DevtoolsTraceDelta {
  if (!isRecord(value) || !Array.isArray(value.records)) return false;
  if (
    !isCanonicalUnsignedDecimal(value.afterSequence) ||
    !isCanonicalUnsignedDecimal(value.earliestRetainedSequence) ||
    !isCanonicalUnsignedDecimal(value.latestSequence) ||
    !isCanonicalUnsignedDecimal(value.lostRecordCount) ||
    typeof value.historyGap !== 'boolean'
  )
    return false;
  const nullableNumber = (entry: unknown) =>
    entry === null || (typeof entry === 'number' && Number.isFinite(entry));
  const nullableString = (entry: unknown) => entry === null || typeof entry === 'string';
  const nullableElement = (entry: unknown) => entry === null || isDevtoolsTraceElementRef(entry);
  return value.records.every((record) => {
    if (!isRecord(record)) return false;
    const inputValid =
      record.input === null ||
      (isRecord(record.input) &&
        typeof record.input.event === 'string' &&
        nullableNumber(record.input.hostX) &&
        nullableNumber(record.input.hostY) &&
        nullableNumber(record.input.referenceX) &&
        nullableNumber(record.input.referenceY) &&
        (record.input.mouseButton === null ||
          (typeof record.input.mouseButton === 'number' &&
            Number.isSafeInteger(record.input.mouseButton) &&
            record.input.mouseButton >= 0 &&
            record.input.mouseButton <= 255)) &&
        nullableNumber(record.input.wheelX) &&
        nullableNumber(record.input.wheelY) &&
        typeof record.input.referenceValid === 'boolean' &&
        typeof record.input.debugProcessed === 'boolean' &&
        typeof record.input.debugConsumed === 'boolean' &&
        typeof record.input.runtimeUiProcessed === 'boolean' &&
        typeof record.input.runtimeUiConsumed === 'boolean' &&
        typeof record.input.runtimeUiWantsPointer === 'boolean' &&
        typeof record.input.gameplayEvent === 'boolean' &&
        typeof record.input.gameplayAdmitted === 'boolean' &&
        typeof record.input.gameplayBlockReason === 'string' &&
        nullableString(record.input.governingLayout) &&
        typeof record.input.governingLayoutMode === 'string' &&
        nullableElement(record.input.rmluiHover) &&
        nullableElement(record.input.rmluiFocus) &&
        typeof record.input.worldEvaluated === 'boolean' &&
        typeof record.input.worldConsumed === 'boolean' &&
        nullableString(record.input.worldHit) &&
        nullableString(record.input.worldHovered) &&
        nullableString(record.input.worldPressed) &&
        nullableString(record.input.worldTarget) &&
        isRecord(record.input.spatial) &&
        Object.keys(record.input.spatial).length === 5 &&
        typeof record.input.spatial.evaluated === 'boolean' &&
        (record.input.spatial.hit === null ||
          (record.input.spatial.evaluated && isDevtoolsSpatialHit(record.input.spatial.hit))) &&
        nullableString(record.input.spatial.layoutSurfaceCandidate) &&
        Array.isArray(record.input.spatial.layoutSurfaceDocuments) &&
        record.input.spatial.layoutSurfaceDocuments.every(
          (document) => typeof document === 'string' && document.length > 0,
        ) &&
        typeof record.input.spatial.layoutSurfaceConsumed === 'boolean');
    const mutationValid =
      record.debuggerMutation === null ||
      (isRecord(record.debuggerMutation) &&
        typeof record.debuggerMutation.sourceFrontend === 'string' &&
        typeof record.debuggerMutation.operation === 'string');
    return (
      isCanonicalUnsignedDecimal(record.sequence) &&
      isCanonicalUnsignedDecimal(record.firstSequence) &&
      isCanonicalUnsignedDecimal(record.globalSequence) &&
      isCanonicalUnsignedDecimal(record.firstGlobalSequence) &&
      (record.hostGeneration === null || isCanonicalUnsignedDecimal(record.hostGeneration)) &&
      (record.runtimeGeneration === null || isCanonicalUnsignedDecimal(record.runtimeGeneration)) &&
      (record.kind === 'input-routing' ||
        record.kind === 'debugger-mutation' ||
        record.kind === 'controller-preview' ||
        record.kind === 'generation') &&
      typeof record.category === 'string' &&
      typeof record.repeatCount === 'number' &&
      Number.isSafeInteger(record.repeatCount) &&
      record.repeatCount > 0 &&
      isCanonicalUnsignedDecimal(record.firstFrame) &&
      isCanonicalUnsignedDecimal(record.lastFrame) &&
      inputValid &&
      mutationValid &&
      typeof record.detail === 'string' &&
      typeof record.generationMarker === 'boolean'
    );
  });
}

export function isDevtoolsConsoleDelta(value: unknown): value is DevtoolsConsoleDelta {
  if (!isRecord(value) || !Array.isArray(value.records)) return false;
  if (
    !isCanonicalUnsignedDecimal(value.afterSequence) ||
    !isCanonicalUnsignedDecimal(value.earliestRetainedSequence) ||
    !isCanonicalUnsignedDecimal(value.latestSequence) ||
    !isCanonicalUnsignedDecimal(value.lostRecordCount) ||
    typeof value.historyGap !== 'boolean'
  )
    return false;
  return value.records.every((record) => {
    if (!isRecord(record)) return false;
    const sourceValid =
      record.source === null ||
      (isRecord(record.source) &&
        typeof record.source.chunk === 'string' &&
        (record.source.line === null ||
          (typeof record.source.line === 'number' &&
            Number.isSafeInteger(record.source.line) &&
            record.source.line > 0)));
    return (
      isCanonicalUnsignedDecimal(record.sequence) &&
      isCanonicalUnsignedDecimal(record.globalSequence) &&
      (record.hostGeneration === null || isCanonicalUnsignedDecimal(record.hostGeneration)) &&
      (record.runtimeGeneration === null || isCanonicalUnsignedDecimal(record.runtimeGeneration)) &&
      isCanonicalUnsignedDecimal(record.frame) &&
      (record.severity === 'info' ||
        record.severity === 'warning' ||
        record.severity === 'error') &&
      typeof record.category === 'string' &&
      typeof record.message === 'string' &&
      sourceValid &&
      typeof record.generationMarker === 'boolean'
    );
  });
}

function isDevtoolsDiagnostic(value: unknown): value is DevtoolsDiagnostic {
  return (
    isRecord(value) &&
    Object.keys(value).every((key) =>
      ['code', 'severity', 'message', 'sourcePath', 'jsonPointer', 'causes'].includes(key),
    ) &&
    typeof value.code === 'string' &&
    (value.severity === 'info' ||
      value.severity === 'warning' ||
      value.severity === 'error' ||
      value.severity === 'fatal') &&
    typeof value.message === 'string' &&
    typeof value.sourcePath === 'string' &&
    typeof value.jsonPointer === 'string' &&
    Array.isArray(value.causes) &&
    value.causes.every(isDevtoolsDiagnostic)
  );
}

export function isDevtoolsDebugReport(value: unknown): value is DevtoolsDebugReport {
  if (
    !isRecord(value) ||
    value.formatVersion !== 1 ||
    !isRecord(value.build) ||
    !Array.isArray(value.capabilities) ||
    !isDevtoolsSnapshot(value.snapshot) ||
    !Array.isArray(value.diagnostics) ||
    !isRecord(value.rmlui) ||
    !isDevtoolsConsoleDelta(value.console) ||
    !isDevtoolsTraceDelta(value.trace)
  )
    return false;
  if (
    !Object.keys(value).every((key) =>
      [
        'formatVersion',
        'build',
        'capabilities',
        'snapshot',
        'diagnostics',
        'rmlui',
        'console',
        'trace',
      ].includes(key),
    ) ||
    !Object.keys(value.build).every((key) =>
      [
        'engineVersion',
        'buildConfiguration',
        'targetPlatform',
        'hostPlatform',
        'renderer',
      ].includes(key),
    ) ||
    !Object.keys(value.rmlui).every((key) => ['contexts', 'debugger'].includes(key))
  )
    return false;

  const snapshot = value.snapshot;
  const contextsMatch =
    Array.isArray(value.rmlui.contexts) &&
    value.rmlui.contexts.length === snapshot.rmlui.length &&
    value.rmlui.contexts.every(
      (context, index) => JSON.stringify(context) === JSON.stringify(snapshot.rmlui[index]),
    );
  const debuggerMatches =
    JSON.stringify(value.rmlui.debugger) === JSON.stringify(snapshot.rmluiDebugger);
  return (
    typeof value.build.engineVersion === 'string' &&
    value.build.engineVersion.length > 0 &&
    typeof value.build.buildConfiguration === 'string' &&
    value.build.buildConfiguration.length > 0 &&
    typeof value.build.targetPlatform === 'string' &&
    value.build.targetPlatform.length > 0 &&
    typeof value.build.hostPlatform === 'string' &&
    value.build.hostPlatform.length > 0 &&
    typeof value.build.renderer === 'string' &&
    value.build.renderer.length > 0 &&
    value.capabilities.every(
      (capability) => typeof capability === 'string' && capability.length > 0,
    ) &&
    value.diagnostics.every(isDevtoolsDiagnostic) &&
    contextsMatch &&
    debuggerMatches
  );
}

function isRuntimeFastForwardStopReason(value: unknown): value is RuntimeFastForwardStopReason {
  return [
    'choice-available',
    'navigation-available',
    'action-available',
    'explicit-input',
    'blocking-ui',
    'ui-target-available',
    'error',
    'budget-exhausted',
    'stabilization-limit',
    'game-end',
    'unloaded',
    'unknown',
  ].includes(String(value));
}

function isRuntimeFastForwardResult(value: unknown): value is RuntimeFastForwardResult {
  if (!isRecord(value)) return false;
  return (
    isRuntimeFastForwardStopReason(value.reason) &&
    typeof value.stepsApplied === 'number' &&
    Number.isInteger(value.stepsApplied) &&
    value.stepsApplied >= 0 &&
    typeof value.ticksApplied === 'number' &&
    Number.isInteger(value.ticksApplied) &&
    value.ticksApplied >= 0 &&
    (value.lastInput === undefined || typeof value.lastInput === 'string') &&
    (value.semanticInputBudget === undefined ||
      (typeof value.semanticInputBudget === 'number' &&
        Number.isInteger(value.semanticInputBudget) &&
        value.semanticInputBudget >= 0)) &&
    (value.simulatedTickBudget === undefined ||
      (typeof value.simulatedTickBudget === 'number' &&
        Number.isInteger(value.simulatedTickBudget) &&
        value.simulatedTickBudget >= 0)) &&
    (value.stabilizationTickBudget === undefined ||
      (typeof value.stabilizationTickBudget === 'number' &&
        Number.isInteger(value.stabilizationTickBudget) &&
        value.stabilizationTickBudget >= 0)) &&
    (value.simulatedSecondsBudget === undefined ||
      (typeof value.simulatedSecondsBudget === 'number' &&
        Number.isFinite(value.simulatedSecondsBudget) &&
        value.simulatedSecondsBudget >= 0)) &&
    (value.diagnostic === undefined || typeof value.diagnostic === 'string') &&
    isRuntimeDebugSnapshot(value.finalSnapshot)
  );
}

function isRuntimeDebugEventKind(value: unknown): value is RuntimeDebugEventKind {
  return [
    'variable-set',
    'variable-reset',
    'inventory-give',
    'inventory-remove',
    'room-teleport',
    'instance-create',
    'instance-replace-configuration',
    'instance-clear-configuration',
    'instance-destroy',
    'room-exit-retarget',
    'object-select',
    'object-clear-selection',
    'action-run',
  ].includes(String(value));
}

function isRuntimeDebugEvent(value: unknown): value is RuntimeDebugEvent {
  if (!isRecord(value)) return false;
  return (
    (value.requestId === undefined || typeof value.requestId === 'string') &&
    isRuntimeDebugEventKind(value.kind) &&
    value.debugOnly === true &&
    typeof value.label === 'string' &&
    (value.message === undefined || typeof value.message === 'string') &&
    (value.target === undefined || isRuntimeDebugEntityRef(value.target)) &&
    (value.secondaryTargets === undefined ||
      (Array.isArray(value.secondaryTargets) &&
        value.secondaryTargets.every(isRuntimeDebugEntityRef))) &&
    (value.rejected === undefined || typeof value.rejected === 'boolean')
  );
}

function isPreviewResolution(value: unknown): value is { width: number; height: number } {
  if (!isRecord(value)) return false;
  return (
    Number.isInteger(value.width) &&
    Number(value.width) > 0 &&
    Number(value.width) <= 10000 &&
    Number.isInteger(value.height) &&
    Number(value.height) > 0 &&
    Number(value.height) <= 10000
  );
}

function isScalePolicy(value: unknown) {
  return (
    isRecord(value) &&
    (value.ui === 'inherit' || value.ui === 'ignore') &&
    (value.text === 'inherit' || value.text === 'ignore')
  );
}

function isAccessibilityScalePolicy(value: unknown) {
  return (
    isRecord(value) &&
    typeof value.enabled === 'boolean' &&
    typeof value.minimum === 'number' &&
    Number.isFinite(value.minimum) &&
    value.minimum > 0 &&
    typeof value.maximum === 'number' &&
    Number.isFinite(value.maximum) &&
    value.maximum >= value.minimum
  );
}

function isAuthoredPreviewEnvironment(value: unknown): value is AuthoredPreviewEnvironment {
  if (!isRecord(value) || !isRecord(value.profile) || !isRecord(value.project)) return false;
  const accessibility = value.project.accessibility;
  return (
    typeof value.profile.name === 'string' &&
    value.profile.name.length > 0 &&
    isPreviewResolution(value.profile.nativeResolution) &&
    isScalePolicy(value.profile.scalePolicy) &&
    isPreviewResolution(value.project.referenceResolution) &&
    (value.project.worldRasterPolicy === 'capped' ||
      value.project.worldRasterPolicy === 'native') &&
    typeof value.project.barColor === 'string' &&
    /^#[0-9a-fA-F]{6}$/.test(value.project.barColor) &&
    isRecord(accessibility) &&
    isAccessibilityScalePolicy(accessibility.uiScale) &&
    isAccessibilityScalePolicy(accessibility.textScale)
  );
}

export function isEditorToPreviewMessage(value: unknown): value is EditorToPreviewMessage {
  if (
    !isRecord(value) ||
    value.version !== PREVIEW_PROTOCOL_VERSION ||
    typeof value.type !== 'string' ||
    typeof value.requestId !== 'string'
  ) {
    return false;
  }
  switch (value.type) {
    case 'play':
    case 'stop':
    case 'runtime-reset':
    case 'runtime-start':
    case 'runtime-stop':
    case 'runtime-continue':
    case 'runtime-fast-forward-to-input':
    case 'runtime-clear-subject-selection':
    case 'runtime-request-debug-snapshot':
    case 'devtools-request-snapshot':
    case 'devtools-request-debug-report':
    case 'devtools-clear-console':
    case 'devtools-clear-trace':
    case 'request-preview-state':
      return true;
    case 'devtools-set-rmlui-debugger':
      return (
        typeof value.visible === 'boolean' &&
        typeof value.context === 'string' &&
        value.context.length > 0
      );
    case 'preview-player-handle':
      return (
        typeof value.leaseId === 'string' &&
        /^[0-9a-f-]{36}$/i.test(value.leaseId) &&
        Number.isSafeInteger(value.transportGeneration) &&
        Number(value.transportGeneration) > 0
      );
    case 'preview-player-request':
      return (
        previewPlayerHandleSchema.safeParse(value.handle).success &&
        previewPlayerOperationSchema.safeParse(value.operation).success
      );
    case 'runtime-request-asset-profiler':
      return value.mode === 'full'
        ? value.sessionId === undefined && value.afterSequence === undefined
        : value.mode === 'delta' &&
            isCanonicalUnsignedDecimal(value.sessionId) &&
            isCanonicalUnsignedDecimal(value.afterSequence);
    case 'runtime-load-compiled-project':
      return (
        typeof value.artifactHandle === 'string' &&
        /^[a-f0-9]{32}$/u.test(value.artifactHandle) &&
        Object.keys(value).every((key) =>
          ['version', 'type', 'requestId', 'artifactHandle'].includes(key),
        )
      );
    case 'runtime-install-prepared-video':
      return (
        typeof value.videoHandle === 'string' &&
        /^[a-f0-9]{32}$/u.test(value.videoHandle) &&
        isCanonicalUnsignedDecimal(value.sessionGeneration) &&
        isCanonicalUnsignedDecimal(value.waitGeneration) &&
        Object.keys(value).every((key) =>
          [
            'version',
            'type',
            'requestId',
            'videoHandle',
            'sessionGeneration',
            'waitGeneration',
          ].includes(key),
        )
      );
    case 'runtime-install-placeholder-video':
      return (
        isCanonicalUnsignedDecimal(value.sessionGeneration) &&
        isCanonicalUnsignedDecimal(value.waitGeneration) &&
        placeholderVideoTimingSchema.safeParse(value.placeholderVideo).success &&
        Object.keys(value).every((key) =>
          [
            'version',
            'type',
            'requestId',
            'sessionGeneration',
            'waitGeneration',
            'placeholderVideo',
          ].includes(key),
        )
      );
    case 'runtime-step':
      return (
        value.deltaSeconds === undefined ||
        (typeof value.deltaSeconds === 'number' &&
          Number.isFinite(value.deltaSeconds) &&
          value.deltaSeconds >= 0)
      );
    case 'runtime-dialogue-choice':
      return typeof value.edgeId === 'string' && value.edgeId.length > 0;
    case 'runtime-scene-choice':
      return typeof value.optionId === 'string' && value.optionId.length > 0;
    case 'runtime-navigate':
      return typeof value.exitId === 'string' && value.exitId.length > 0;
    case 'runtime-select-subjects':
      return Array.isArray(value.subjects) && value.subjects.every(isPreviewInteractionSubject);
    case 'runtime-primary-activate':
    case 'runtime-open-verb-menu':
      return isPreviewInteractionSubject(value.subject);
    case 'runtime-run-interaction':
      return (
        typeof value.verbId === 'string' &&
        value.verbId.length > 0 &&
        Array.isArray(value.bindings) &&
        value.bindings.every(
          (binding) =>
            isRecord(binding) &&
            typeof binding.slotId === 'string' &&
            binding.slotId.length > 0 &&
            isPreviewInteractionSubject(binding.subject),
        )
      );
    case 'runtime-set-variable':
      return (
        typeof value.variableId === 'string' &&
        value.variableId.length > 0 &&
        'value' in value &&
        value.value !== undefined
      );
    case 'runtime-reset-variable':
      return typeof value.variableId === 'string' && value.variableId.length > 0;
    case 'runtime-give-object':
    case 'runtime-remove-inventory-object':
      return typeof value.objectId === 'string' && value.objectId.length > 0;
    case 'runtime-teleport-room':
      return typeof value.roomId === 'string' && value.roomId.length > 0;
    case 'runtime-create-instance':
      return (
        ['room', 'character', 'interactable'].includes(String(value.instanceKind)) &&
        ['definition', 'archetype', 'compiled', 'effective'].includes(String(value.sourceKind)) &&
        typeof value.sourceId === 'string' &&
        value.sourceId.length > 0
      );
    case 'runtime-replace-instance-configuration':
      return (
        ['room', 'character', 'interactable'].includes(String(value.instanceKind)) &&
        typeof value.instanceId === 'string' &&
        value.instanceId.length > 0 &&
        ['archetype', 'compiled', 'effective'].includes(String(value.sourceKind)) &&
        typeof value.sourceId === 'string' &&
        value.sourceId.length > 0
      );
    case 'runtime-clear-instance-configuration':
    case 'runtime-destroy-instance':
      return (
        ['room', 'character', 'interactable'].includes(String(value.instanceKind)) &&
        typeof value.instanceId === 'string' &&
        value.instanceId.length > 0
      );
    case 'runtime-retarget-room-exit':
      return (
        typeof value.roomId === 'string' &&
        value.roomId.length > 0 &&
        typeof value.exitId === 'string' &&
        value.exitId.length > 0 &&
        typeof value.targetRoomId === 'string' &&
        value.targetRoomId.length > 0
      );
    case 'load-preview-document':
    case 'update-preview-document': {
      if (!isPreviewDocument(value.document)) return false;
      return value.document.kind === 'layout-preview'
        ? isAuthoredPreviewEnvironment(value.environment)
        : value.environment === undefined;
    }
    case 'apply-focused-editor-document':
      return (
        typeof value.applySequence === 'number' &&
        Number.isSafeInteger(value.applySequence) &&
        value.applySequence >= 0 &&
        focusedRecordPreviewDocumentSchema.safeParse(value.document).success &&
        (value.retiredOverlayIds === undefined ||
          (isRecord(value.document) &&
            (value.document.kind === 'stage-preview' ||
              value.document.kind === 'composition-preview' ||
              value.document.kind === 'room-preview') &&
            Array.isArray(value.retiredOverlayIds) &&
            value.retiredOverlayIds.length <= 8192 &&
            value.retiredOverlayIds.every(
              (id) => typeof id === 'string' && id.length > 0 && id.length <= 16384,
            ) &&
            new Set(value.retiredOverlayIds).size === value.retiredOverlayIds.length))
      );
    case 'apply-stage-transform-delta':
      return (
        typeof value.applySequence === 'number' &&
        Number.isSafeInteger(value.applySequence) &&
        value.applySequence > 0 &&
        stageTransformDeltaSchema.safeParse(value.delta).success
      );
    case 'apply-stage-transient-patch':
      return (
        Object.keys(value).every((key) =>
          ['version', 'type', 'requestId', 'patch'].includes(key),
        ) && stageTransientPatchSchema.safeParse(value.patch).success
      );
    case 'clear-stage-transient-patch':
    case 'mark-stage-transient-committed':
      return (
        Object.keys(value).every((key) =>
          ['version', 'type', 'requestId', 'clear'].includes(key),
        ) && stageTransientClearSchema.safeParse(value.clear).success
      );
    case 'set-focused-preview-sample-time':
      return (
        Object.keys(value).every((key) =>
          [
            'version',
            'type',
            'requestId',
            'generation',
            'requestSeq',
            'sampleTimeMs',
            'textPlaybackAction',
            'revealMode',
            'videoTargetNodePath',
            'speechAudition',
            'dialogueSpeechScrub',
          ].includes(key),
        ) &&
        (value.speechAudition === undefined ||
          (value.sampleTimeMs !== null &&
            value.videoTargetNodePath === undefined &&
            value.textPlaybackAction === undefined &&
            value.revealMode === undefined &&
            focusedSpeechAuditionSchema.safeParse(value.speechAudition).success)) &&
        (value.dialogueSpeechScrub === undefined ||
          (value.sampleTimeMs !== null &&
            value.speechAudition === undefined &&
            value.videoTargetNodePath === undefined &&
            value.textPlaybackAction === undefined &&
            value.revealMode !== undefined &&
            dialogueSpeechScrubSchema.safeParse(value.dialogueSpeechScrub).success)) &&
        (value.textPlaybackAction === undefined ||
          (value.sampleTimeMs !== null &&
            value.videoTargetNodePath === undefined &&
            typeof value.textPlaybackAction === 'string' &&
            ['sample', 'advance', 'click', 'replay'].includes(value.textPlaybackAction))) &&
        (value.revealMode === undefined ||
          (value.sampleTimeMs !== null &&
            value.videoTargetNodePath === undefined &&
            typeof value.revealMode === 'string' &&
            ['ordinary', 'instant', 'click-ahead'].includes(value.revealMode))) &&
        (value.videoTargetNodePath === undefined ||
          (value.sampleTimeMs !== null &&
            Array.isArray(value.videoTargetNodePath) &&
            value.videoTargetNodePath.length >= 1 &&
            value.videoTargetNodePath.length <= 128 &&
            value.videoTargetNodePath.every(
              (segment) => typeof segment === 'string' && entityIdPattern.test(segment),
            ))) &&
        typeof value.generation === 'number' &&
        Number.isSafeInteger(value.generation) &&
        value.generation > 0 &&
        typeof value.requestSeq === 'number' &&
        Number.isSafeInteger(value.requestSeq) &&
        value.requestSeq > 0 &&
        (value.sampleTimeMs === null ||
          (typeof value.sampleTimeMs === 'number' &&
            Number.isSafeInteger(value.sampleTimeMs) &&
            value.sampleTimeMs >= 0 &&
            value.sampleTimeMs <= 86_400_000))
      );
    case 'control-focused-simulation':
      return (
        typeof value.requestId === 'string' &&
        typeof value.generation === 'number' &&
        Number.isSafeInteger(value.generation) &&
        value.generation > 0 &&
        Object.keys(value).every((key) =>
          ['version', 'type', 'requestId', 'generation', 'action', 'value'].includes(key),
        ) &&
        focusedSimulationCommandSchema.safeParse(value).success
      );
    case 'set-focused-audio-audition':
      return (
        Object.keys(value).every((key) =>
          ['version', 'type', 'requestId', 'generation', 'action', 'camera', 'nodePath'].includes(
            key,
          ),
        ) &&
        typeof value.generation === 'number' &&
        Number.isSafeInteger(value.generation) &&
        value.generation > 0 &&
        (value.camera === 'authored' || value.camera === 'workspace') &&
        (value.action === 'play' || value.action === 'stop'
          ? value.nodePath === undefined
          : ['solo-source', 'solo-video', 'trigger', 'restart'].some(
              (action) => action === value.action,
            ) &&
            Array.isArray(value.nodePath) &&
            value.nodePath.length > 0 &&
            value.nodePath.length <= 128 &&
            value.nodePath.every(
              (part) => typeof part === 'string' && part.length > 0 && part.length <= 256,
            ))
      );
    case 'set-focused-controller-mode':
      return (
        Object.keys(value).every((key) =>
          ['version', 'type', 'requestId', 'generation', 'requestSeq', 'action', 'inputs'].includes(
            key,
          ),
        ) &&
        typeof value.generation === 'number' &&
        Number.isSafeInteger(value.generation) &&
        value.generation > 0 &&
        typeof value.requestSeq === 'number' &&
        Number.isSafeInteger(value.requestSeq) &&
        value.requestSeq > 0 &&
        (value.action === 'play' || value.action === 'pause' || value.action === 'reset') &&
        (value.inputs === undefined ||
          (value.action === 'play' &&
            isRecord(value.inputs) &&
            Object.keys(value.inputs).length <= 8192 &&
            Object.entries(value.inputs).every(
              ([name, input]) =>
                name.length <= 16384 && (typeof input !== 'string' || input.length <= 16384),
            ) &&
            compiledCompositionSchemas.values.safeParse(value.inputs).success))
      );
    case 'set-focused-layout-feed-image':
      return (
        Object.keys(value).every((key) =>
          ['version', 'type', 'requestId', 'port', 'image'].includes(key),
        ) &&
        typeof value.port === 'string' &&
        layoutContractIdPattern.test(value.port) &&
        (value.image === null ||
          (isRecord(value.image) &&
            Object.keys(value.image).length === 3 &&
            typeof value.image.width === 'number' &&
            Number.isInteger(value.image.width) &&
            value.image.width >= 1 &&
            value.image.width <= 2048 &&
            typeof value.image.height === 'number' &&
            Number.isInteger(value.image.height) &&
            value.image.height >= 1 &&
            value.image.height <= 2048 &&
            typeof value.image.rgbaBase64 === 'string' &&
            value.image.rgbaBase64.length > 0 &&
            value.image.rgbaBase64.length <= 24 * 1024 * 1024))
      );
    case 'clear-focused-layout-feed-images':
      return Object.keys(value).every((key) => ['version', 'type', 'requestId'].includes(key));
    case 'set-preview-mode':
      return isPreviewMode(value.mode);
    case 'reset-stage-workspace-camera':
      return true;
    case 'set-stage-viewport-edit':
      return value.configuration === null || isStageViewportEditConfig(value.configuration);
    case 'set-stage-viewport-inspection':
      return value.inspection === null || isStageViewportInspectionConfig(value.inspection);
    case 'set-stage-viewport-style':
      return (
        isWorldViewportStyle(value.style) &&
        (value.canvasStyle === undefined || isWorldViewportStyle(value.canvasStyle)) &&
        typeof value.showHitRegions === 'boolean' &&
        (value.fadeHitRegions === undefined || typeof value.fadeHitRegions === 'boolean') &&
        !(value.showHitRegions && value.fadeHitRegions)
      );
    case 'set-stage-camera-preview':
      return value.preferences === null || isCameraPreviewPlacement(value.preferences);
    case 'finish-stage-viewport-drag':
      return typeof value.configurationId === 'string' && typeof value.dragId === 'string';
    case 'clear-stage-viewport-overlays':
      return typeof value.configurationId === 'string';
    case 'set-engine-settings':
      return isEnginePreviewSettings(value.settings);
    case 'set-preview-activity':
      return (
        typeof value.active === 'boolean' &&
        (value.visible === undefined || typeof value.visible === 'boolean')
      );
    case 'set-preview-wheel-routing':
      return (
        (value.policy === 'editor-scroll' || value.policy === 'preview-input') &&
        typeof value.routeId === 'string' &&
        value.routeId.length > 0
      );
    case 'set-preview-shortcut-mode':
      return (
        value.mode === 'edit' || value.mode === 'interactive' || value.mode === 'passive-preview'
      );
    case 'request-preview-snapshot':
      return typeof value.snapshotId === 'string';
    default:
      return false;
  }
}

export function isPreviewHelloMessage(value: unknown): value is PreviewHelloMessage {
  return (
    isRecord(value) &&
    value.type === 'noveltea-preview-hello' &&
    value.version === PREVIEW_PROTOCOL_VERSION &&
    typeof value.sessionToken === 'string'
  );
}

export function isPreviewToEditorMessage(value: unknown): value is PreviewToEditorMessage {
  if (
    !isRecord(value) ||
    value.version !== PREVIEW_PROTOCOL_VERSION ||
    typeof value.type !== 'string'
  ) {
    return false;
  }
  switch (value.type) {
    case 'stage-viewport-inspection':
      return (
        typeof value.requestId === 'string' && isStageViewportInspectionSnapshot(value.snapshot)
      );
    case 'stage-camera-preview-preferences':
      return (
        typeof value.configurationId === 'string' &&
        value.configurationId.length > 0 &&
        typeof value.routeId === 'string' &&
        value.routeId.length > 0 &&
        isCameraPreviewPlacement(value.preferences)
      );
    case 'stage-viewport-shortcut':
      return (
        typeof value.configurationId === 'string' &&
        typeof value.routeId === 'string' &&
        typeof value.tool === 'string' &&
        [
          'select',
          'move',
          'rotate',
          'scale',
          'orientation',
          'pivot',
          'toggleCameraPreview',
        ].includes(value.tool)
      );
    case 'stage-viewport-hover':
      return (
        typeof value.configurationId === 'string' &&
        value.configurationId.length > 0 &&
        typeof value.routeId === 'string' &&
        value.routeId.length > 0 &&
        typeof value.hoverEpoch === 'number' &&
        Number.isSafeInteger(value.hoverEpoch) &&
        value.hoverEpoch > 0 &&
        typeof value.cursor === 'string' &&
        STAGE_VIEWPORT_CURSORS.some((cursor) => cursor === value.cursor)
      );
    case 'stage-viewport-drop':
      return (
        typeof value.configurationId === 'string' &&
        typeof value.routeId === 'string' &&
        typeof value.revision === 'string' &&
        /^sha256:[0-9a-f]{64}$/.test(value.revision) &&
        isCanvasDropRecord(value.record) &&
        Array.isArray(value.point) &&
        value.point.length === 2 &&
        value.point.every((v) => typeof v === 'number' && Number.isFinite(v))
      );
    case 'stage-viewport-selection':
      return (
        typeof value.configurationId === 'string' &&
        typeof value.routeId === 'string' &&
        Array.isArray(value.selectionPath) &&
        value.selectionPath.length <= 128 &&
        value.selectionPath.every(
          (id) => typeof id === 'string' && (id === 'composition:' || /^[a-z][a-z0-9-]*$/.test(id)),
        ) &&
        (value.modelNode === undefined ||
          (typeof value.modelNode === 'number' &&
            Number.isInteger(value.modelNode) &&
            value.modelNode >= 0 &&
            value.modelNode <= 0xffffffff &&
            value.selectionPath.length > 0 &&
            (value.selectionPaths === undefined ||
              (Array.isArray(value.selectionPaths) && value.selectionPaths.length === 1)))) &&
        (value.selectionPaths === undefined ||
          (isViewportPaths(value.selectionPaths, true) &&
            JSON.stringify(value.selectionPaths.at(-1) ?? []) ===
              JSON.stringify(value.selectionPath)))
      );
    case 'room-viewport-selection': {
      const mount = value.mount;
      const id = (candidate: unknown) =>
        typeof candidate === 'string' && /^[a-z][a-z0-9-]*$/.test(candidate);
      return (
        typeof value.configurationId === 'string' &&
        value.configurationId.length > 0 &&
        typeof value.routeId === 'string' &&
        value.routeId.length > 0 &&
        typeof value.revision === 'string' &&
        /^sha256:[0-9a-f]{64}$/.test(value.revision) &&
        typeof value.open === 'boolean' &&
        !Object.hasOwn(value, 'target') &&
        (mount === null
          ? !value.open
          : isRecord(mount) &&
            Object.keys(mount).every((key) =>
              ['slotId', 'stageId', 'compositionId'].includes(key),
            ) &&
            id(mount.slotId) &&
            (id(mount.stageId) ||
              (typeof mount.stageId === 'string' &&
                /^room:[a-z][a-z0-9]*(?:-[a-z0-9]+)*:[a-z][a-z0-9]*(?:-[a-z0-9]+)*$/u.test(
                  mount.stageId,
                ) &&
                mount.stageId.endsWith(`:${String(mount.slotId)}`))) &&
            (mount.compositionId === undefined || id(mount.compositionId)))
      );
    }
    case 'stage-viewport-drag':
      return (
        typeof value.configurationId === 'string' &&
        typeof value.routeId === 'string' &&
        typeof value.dragId === 'string' &&
        (value.handle === undefined ||
          (typeof value.handle === 'string' && value.handle.length <= 128)) &&
        (value.deltaSummary === undefined ||
          (typeof value.deltaSummary === 'string' && value.deltaSummary.length <= 256)) &&
        (value.localFallback === undefined || typeof value.localFallback === 'boolean') &&
        ((value.phase === 'begin' &&
          ((value.intentKind === 'group' &&
            value.nodePath === undefined &&
            isViewportPaths(value.nodePaths) &&
            value.nodePaths.length > 1) ||
            ((value.intentKind === undefined ||
              value.intentKind === 'bounds' ||
              value.intentKind === 'attachment' ||
              value.intentKind === 'model-node' ||
              value.intentKind === 'stage-parameter') &&
              value.nodePaths === undefined &&
              (value.nodePath === undefined || isViewportEditPath(value.nodePath))))) ||
          value.phase === 'cancel' ||
          ((value.phase === 'update' || value.phase === 'release') &&
            ((value.intent === undefined &&
              value.transform === undefined &&
              isFiniteVec3(value.position)) ||
              (value.intent === undefined &&
                value.position === undefined &&
                isViewportTransform(value.transform)) ||
              (value.position === undefined &&
                value.transform === undefined &&
                isViewportGestureIntent(value.intent)))))
      );
    case 'ready':
      return (
        Array.isArray(value.capabilities) &&
        value.capabilities.every((item) => typeof item === 'string') &&
        typeof value.hostGeneration === 'number' &&
        Number.isSafeInteger(value.hostGeneration) &&
        value.hostGeneration > 0 &&
        typeof value.transportGeneration === 'number' &&
        Number.isSafeInteger(value.transportGeneration) &&
        value.transportGeneration > 0 &&
        shaderVariantSchema.safeParse(value.activeShaderVariant).success
      );
    case 'capabilities':
      return (
        Array.isArray(value.capabilities) &&
        value.capabilities.every((item) => typeof item === 'string')
      );
    case 'preview-player-handle-result':
      return (
        typeof value.requestId === 'string' &&
        previewPlayerHandleSchema.safeParse(value.handle).success
      );
    case 'preview-player-result':
      return (
        typeof value.requestId === 'string' &&
        previewPlayerHandleSchema.safeParse(value.requestHandle).success &&
        previewPlayerNativeResponseSchema.safeParse(value.response).success
      );
    case 'command-result':
      return (
        typeof value.requestId === 'string' &&
        typeof value.ok === 'boolean' &&
        (value.error === undefined || typeof value.error === 'string') &&
        (value.errorCode === undefined || typeof value.errorCode === 'string') &&
        value.snapshot === undefined &&
        value.payload === undefined &&
        value.state === undefined
      );
    case 'focused-simulation-state':
      return value.state === null || focusedSimulationStateSchema.safeParse(value.state).success;
    case 'focused-controller-state': {
      if (
        typeof value.generation !== 'number' ||
        !Number.isSafeInteger(value.generation) ||
        value.generation <= 0 ||
        (value.mode !== 'neutral' && value.mode !== 'live-play' && value.mode !== 'live-paused')
      )
        return false;
      const result = value.settlement;
      if (result === undefined) return true;
      if (value.mode !== 'live-paused' || !isRecord(result)) return false;
      if (result.kind === 'cancelled' || result.kind === 'faulted')
        return result.outcome === undefined && result.payload === undefined;
      return (
        result.kind === 'finished' &&
        typeof result.outcome === 'string' &&
        result.outcome.length > 0 &&
        (result.payload === undefined ||
          typeof result.payload === 'boolean' ||
          typeof result.payload === 'string' ||
          (typeof result.payload === 'number' && Number.isFinite(result.payload)))
      );
    }
    case 'preview-state':
      return isPreviewStateSnapshot(value.state);
    case 'preview-snapshot':
      return typeof value.snapshotId === 'string' && typeof value.dataUrl === 'string';
    case 'runtime-debug-snapshot':
      return (
        (value.requestId === undefined || typeof value.requestId === 'string') &&
        isRuntimeDebugSnapshot(value.snapshot)
      );
    case 'devtools-snapshot':
      return (
        (value.requestId === undefined || typeof value.requestId === 'string') &&
        isDevtoolsSnapshot(value.snapshot)
      );
    case 'devtools-debug-report':
      return typeof value.requestId === 'string' && isDevtoolsDebugReport(value.report);
    case 'devtools-console-delta':
      return isDevtoolsConsoleDelta(value.delta);
    case 'devtools-trace-delta':
      return isDevtoolsTraceDelta(value.delta);
    case 'runtime-asset-profiler':
      return typeof value.requestId === 'string' && isAssetProfilerWirePayload(value.payload);
    case 'runtime-debug-event':
      return (
        (value.requestId === undefined || typeof value.requestId === 'string') &&
        isRuntimeDebugEvent(value.event)
      );
    case 'runtime-fast-forward-result':
      return typeof value.requestId === 'string' && isRuntimeFastForwardResult(value.result);
    case 'preview-diagnostic':
      return isPreviewDiagnosticMessage(value.diagnostic);
    case 'focused-document-applied':
      return (
        typeof value.requestId === 'string' &&
        typeof value.hostGeneration === 'number' &&
        Number.isSafeInteger(value.hostGeneration) &&
        value.hostGeneration > 0 &&
        typeof value.applySequence === 'number' &&
        Number.isSafeInteger(value.applySequence) &&
        value.applySequence >= 0 &&
        appliedPreviewDocumentResultSchema.safeParse(value.result).success &&
        Array.isArray(value.diagnostics) &&
        value.diagnostics.every(isPreviewDiagnosticMessage)
      );
    case 'preview-diagnostics-replaced':
      return (
        typeof value.scopeKey === 'string' &&
        value.scopeKey.length > 0 &&
        Array.isArray(value.diagnostics) &&
        value.diagnostics.every(isPreviewDiagnosticMessage)
      );
    case 'preview-object-selected':
    case 'preview-object-hovered':
      return (
        typeof value.objectId === 'string' &&
        (value.position === undefined || isPosition(value.position))
      );
    case 'preview-interacted':
      return value.interaction === 'pointer' || value.interaction === 'focus';
    case 'preview-wheel':
      return (
        typeof value.routeId === 'string' &&
        value.routeId.length > 0 &&
        typeof value.deltaX === 'number' &&
        Number.isFinite(value.deltaX) &&
        typeof value.deltaY === 'number' &&
        Number.isFinite(value.deltaY) &&
        (value.deltaMode === 0 || value.deltaMode === 1 || value.deltaMode === 2) &&
        typeof value.shiftKey === 'boolean' &&
        typeof value.ctrlKey === 'boolean' &&
        typeof value.altKey === 'boolean' &&
        typeof value.metaKey === 'boolean'
      );
    case 'fps-counter':
      return (
        typeof value.fps === 'number' &&
        Number.isFinite(value.fps) &&
        value.fps >= 0 &&
        typeof value.frameTimeMs === 'number' &&
        Number.isFinite(value.frameTimeMs) &&
        value.frameTimeMs >= 0 &&
        typeof value.fpsCap === 'number' &&
        Number.isFinite(value.fpsCap) &&
        value.fpsCap >= 0 &&
        value.fpsCap <= 1000
      );
    case 'object-clicked':
      return (
        typeof value.objectId === 'string' &&
        isPosition(value.position) &&
        isPosition(value.pointerPosition)
      );
    case 'runtime-error':
      return typeof value.message === 'string';
    default:
      return false;
  }
}

export function validatePreviewHandshake(
  event: MessageEvent,
  iframeWindow: Window | null,
  session: EnginePreviewSession,
): event is MessageEvent<PreviewHelloMessage> {
  return (
    event.source === iframeWindow &&
    event.origin === session.origin &&
    isPreviewHelloMessage(event.data) &&
    event.data.sessionToken === session.sessionToken
  );
}
