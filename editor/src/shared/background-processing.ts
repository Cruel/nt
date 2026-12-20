import { z } from 'zod';

export const BACKGROUND_RESOURCE_PRESETS = ['low', 'balanced', 'maximum'] as const;
export type BackgroundResourcePreset = (typeof BACKGROUND_RESOURCE_PRESETS)[number];

export interface BackgroundResourceLimits {
  readonly preset: BackgroundResourcePreset;
  /** Maximum concurrent speculative background encodes. */
  readonly maxBackgroundJobs: number;
  /** Maximum total concurrent encodes when interactive/demanded work arrives. */
  readonly maxTotalJobs: number;
  /** FFmpeg `-threads` cap per encode process. */
  readonly ffmpegThreads: number;
  /** OS scheduling priority hint for background preparation subprocesses. */
  readonly processPriority: 'low' | 'below-normal' | 'normal';
}

export const BACKGROUND_RESOURCE_LIMITS: Readonly<
  Record<BackgroundResourcePreset, BackgroundResourceLimits>
> = {
  low: {
    preset: 'low',
    maxBackgroundJobs: 1,
    maxTotalJobs: 1,
    ffmpegThreads: 1,
    processPriority: 'low',
  },
  balanced: {
    preset: 'balanced',
    maxBackgroundJobs: 1,
    maxTotalJobs: 2,
    ffmpegThreads: 2,
    processPriority: 'below-normal',
  },
  maximum: {
    preset: 'maximum',
    maxBackgroundJobs: 2,
    maxTotalJobs: 4,
    ffmpegThreads: 4,
    processPriority: 'normal',
  },
};

export interface BackgroundProcessingPreferences {
  resourcePreset: BackgroundResourcePreset;
  paused: boolean;
}

export const DEFAULT_BACKGROUND_PROCESSING_PREFERENCES: BackgroundProcessingPreferences = {
  resourcePreset: 'balanced',
  paused: false,
};

export const backgroundProcessingPreferencesSchema = z
  .object({
    resourcePreset: z.enum(BACKGROUND_RESOURCE_PRESETS),
    paused: z.boolean(),
  })
  .strict();

export function normalizeBackgroundProcessingPreferences(
  value: unknown,
): BackgroundProcessingPreferences {
  const candidate =
    value && typeof value === 'object' ? (value as Partial<BackgroundProcessingPreferences>) : {};
  const preset = BACKGROUND_RESOURCE_PRESETS.includes(
    candidate.resourcePreset as BackgroundResourcePreset,
  )
    ? (candidate.resourcePreset as BackgroundResourcePreset)
    : DEFAULT_BACKGROUND_PROCESSING_PREFERENCES.resourcePreset;
  const paused =
    typeof candidate.paused === 'boolean'
      ? candidate.paused
      : DEFAULT_BACKGROUND_PROCESSING_PREFERENCES.paused;
  return { resourcePreset: preset, paused };
}

export const MEDIA_FAILURE_KINDS = [
  'invalid-content',
  'source-drift',
  'cancelled',
  'timeout',
  'diagnostic-overflow',
  'output-size-limit',
  'infrastructure',
] as const;

export type MediaFailureKind = (typeof MEDIA_FAILURE_KINDS)[number];

export const VIDEO_PREPARATION_PHASES = [
  'queued',
  'probing',
  'encoding',
  'encoding-alpha',
  'verifying',
  'finalizing',
] as const;

export type VideoPreparationPhase = (typeof VIDEO_PREPARATION_PHASES)[number];

export type BackgroundTaskOperation = 'prepare-import' | 'prepare-preview' | 'prepare-export';

export type BackgroundTaskState =
  | 'queued'
  | 'preparing'
  | 'paused'
  | 'ready'
  | 'cancelled'
  | 'failed';

export interface BackgroundTaskItem {
  id: string;
  assetId?: string;
  clipLabel: string;
  sourcePath: string;
  revision: string;
  operation: BackgroundTaskOperation;
  state: BackgroundTaskState;
  phase?: VideoPreparationPhase;
  progress: number | null;
  startedAtMs: number | null;
  elapsedMs: number;
  demanded: boolean;
  consumerCount: number;
  failureKind?: MediaFailureKind;
  message?: string;
}

export interface BackgroundProcessingSnapshot {
  preset: BackgroundResourcePreset;
  paused: boolean;
  activeCount: number;
  queuedCount: number;
  cancelledCount: number;
  failedCount: number;
  readyCount: number;
  aggregateProgress: number | null;
  tasks: BackgroundTaskItem[];
}

export const EMPTY_BACKGROUND_PROCESSING_SNAPSHOT: BackgroundProcessingSnapshot = {
  preset: 'balanced',
  paused: false,
  activeCount: 0,
  queuedCount: 0,
  cancelledCount: 0,
  failedCount: 0,
  readyCount: 0,
  aggregateProgress: null,
  tasks: [],
};

export const VIDEO_PREPARATION_STATE_SCHEMA = 'noveltea.editor.video-preparation-state' as const;
export const VIDEO_PREPARATION_STATE_VERSION = 1 as const;

export const persistedVideoPreparationStateSchema = z
  .object({
    schema: z.literal(VIDEO_PREPARATION_STATE_SCHEMA),
    version: z.literal(VIDEO_PREPARATION_STATE_VERSION),
    cancelled: z.record(
      z.string(),
      z
        .object({
          revision: z.string().min(1),
          assetId: z.string().min(1).optional(),
          clipLabel: z.string().min(1).optional(),
          cancelledAtMs: z.number().int().nonnegative(),
        })
        .strict(),
    ),
    interrupted: z.record(
      z.string(),
      z
        .object({
          revision: z.string().min(1),
          assetId: z.string().min(1).optional(),
          clipLabel: z.string().min(1).optional(),
          demanded: z.boolean().optional(),
        })
        .strict(),
    ),
  })
  .strict();

export type PersistedVideoPreparationState = z.infer<typeof persistedVideoPreparationStateSchema>;

export function emptyPersistedVideoPreparationState(): PersistedVideoPreparationState {
  return {
    schema: VIDEO_PREPARATION_STATE_SCHEMA,
    version: VIDEO_PREPARATION_STATE_VERSION,
    cancelled: {},
    interrupted: {},
  };
}
