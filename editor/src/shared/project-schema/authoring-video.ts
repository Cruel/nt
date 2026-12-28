import { z } from 'zod';
import type { AuthoringProject } from './authoring-project';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

export const VIDEO_MAX_RESOLUTION_DIMENSION = 8192;
export const VIDEO_SETTINGS_DEBOUNCE_MS = 350;

export const videoQualityValues = ['low', 'medium', 'high', 'very-high', 'lossless'] as const;
export type VideoQuality = (typeof videoQualityValues)[number];
export const DEFAULT_VIDEO_QUALITY: VideoQuality = 'high';

export const videoQualitySchema = z.enum(videoQualityValues);

export const videoMaxResolutionPresetValues = ['2160p', '1440p', '1080p', '720p', '480p'] as const;
export type VideoMaxResolutionPreset = (typeof videoMaxResolutionPresetValues)[number];

export interface VideoBounds {
  width: number;
  height: number;
}

export const VIDEO_MAX_RESOLUTION_PRESET_BOUNDS: Readonly<
  Record<VideoMaxResolutionPreset, VideoBounds>
> = Object.freeze({
  '2160p': Object.freeze({ width: 3840, height: 2160 }),
  '1440p': Object.freeze({ width: 2560, height: 1440 }),
  '1080p': Object.freeze({ width: 1920, height: 1080 }),
  '720p': Object.freeze({ width: 1280, height: 720 }),
  '480p': Object.freeze({ width: 854, height: 480 }),
});

export const videoMaxResolutionSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('project') }),
  strict({ kind: z.literal('source') }),
  strict({
    kind: z.literal('preset'),
    preset: z.enum(videoMaxResolutionPresetValues),
  }),
  strict({
    kind: z.literal('custom'),
    width: z.number().int().positive().max(VIDEO_MAX_RESOLUTION_DIMENSION),
    height: z.number().int().positive().max(VIDEO_MAX_RESOLUTION_DIMENSION),
  }),
]);
export type VideoMaxResolution = z.infer<typeof videoMaxResolutionSchema>;

export const DEFAULT_VIDEO_MAX_RESOLUTION: VideoMaxResolution = Object.freeze({ kind: 'project' });

export const videoEncodingSettingsSchema = strict({
  quality: videoQualitySchema.optional(),
  maxResolution: videoMaxResolutionSchema.optional(),
});
export type VideoEncodingSettings = z.infer<typeof videoEncodingSettingsSchema>;
export type ProjectVideoSettings = VideoEncodingSettings;

export const DEFAULT_PROJECT_VIDEO_SETTINGS: ProjectVideoSettings = Object.freeze({});

export const playVideoQualityModeValues = ['editor', 'export'] as const;
export type PlayVideoQualityMode = (typeof playVideoQualityModeValues)[number];
export const DEFAULT_PLAY_VIDEO_QUALITY_MODE: PlayVideoQualityMode = 'editor';
export const playVideoQualityModeSchema = z.enum(playVideoQualityModeValues);

export type VideoSettingOrigin = 'default' | 'project' | 'asset' | 'platform';

export interface VideoSizeEstimateRange {
  minBytes: number;
  maxBytes: number;
}

export interface EffectiveVideoSetting<T> {
  value: T;
  origin: VideoSettingOrigin;
}

export interface EffectiveVideoEncoding {
  quality: EffectiveVideoSetting<VideoQuality>;
  maxResolution: EffectiveVideoSetting<VideoMaxResolution>;
  /** Effective distribution bounding box, or null when set to source size. */
  distributionBounds: VideoBounds | null;
  /** Effective working preview bounding box after applying the local editor ceiling. */
  workingBounds: VideoBounds;
  /** Fitted distribution dimensions when source dimensions are known. */
  distributionDimensions: VideoBounds | null;
  /** Fitted working preview dimensions when source dimensions are known. */
  workingDimensions: VideoBounds | null;
}

export function workingCeilingBoundsForHeight(workingHeight: number): VideoBounds {
  const height = Math.max(2, Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(workingHeight)));
  const width = Math.max(
    2,
    Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc((height * 16) / 9)),
  );
  return { width, height };
}

export function resolveVideoMaxResolutionBounds(
  maxResolution: VideoMaxResolution,
  referenceResolution: VideoBounds,
): VideoBounds | null {
  switch (maxResolution.kind) {
    case 'source':
      return null;
    case 'project':
      return {
        width: Math.max(
          1,
          Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(referenceResolution.width)),
        ),
        height: Math.max(
          1,
          Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(referenceResolution.height)),
        ),
      };
    case 'preset':
      return { ...VIDEO_MAX_RESOLUTION_PRESET_BOUNDS[maxResolution.preset] };
    case 'custom':
      return {
        width: Math.max(
          1,
          Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(maxResolution.width)),
        ),
        height: Math.max(
          1,
          Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(maxResolution.height)),
        ),
      };
  }
}

export function resolveWorkingVideoBounds(
  distributionBounds: VideoBounds | null,
  workingHeight: number,
): VideoBounds {
  const ceiling = workingCeilingBoundsForHeight(workingHeight);
  if (!distributionBounds) return ceiling;
  return {
    width: Math.min(distributionBounds.width, ceiling.width),
    height: Math.min(distributionBounds.height, ceiling.height),
  };
}

export function fitVideoDimensions(source: VideoBounds, bounds: VideoBounds | null): VideoBounds {
  const sourceWidth = Math.max(1, Math.trunc(source.width));
  const sourceHeight = Math.max(1, Math.trunc(source.height));
  if (!bounds) {
    return {
      width: Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, sourceWidth),
      height: Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, sourceHeight),
    };
  }
  const maxWidth = Math.max(1, Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(bounds.width)));
  const maxHeight = Math.max(
    1,
    Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(bounds.height)),
  );
  const ratio = Math.min(1, maxWidth / sourceWidth, maxHeight / sourceHeight);
  return {
    width: Math.max(1, Math.round(sourceWidth * ratio)),
    height: Math.max(1, Math.round(sourceHeight * ratio)),
  };
}

export function resolveEffectiveVideoEncoding(options: {
  projectSettings?: ProjectVideoSettings;
  assetEncoding?: VideoEncodingSettings;
  platformEncoding?: VideoEncodingSettings;
  referenceResolution: VideoBounds;
  workingHeight: number;
  sourceDimensions?: VideoBounds | null;
}): EffectiveVideoEncoding {
  const quality: EffectiveVideoSetting<VideoQuality> = options.platformEncoding?.quality
    ? { value: options.platformEncoding.quality, origin: 'platform' }
    : options.assetEncoding?.quality
      ? { value: options.assetEncoding.quality, origin: 'asset' }
      : options.projectSettings?.quality
        ? { value: options.projectSettings.quality, origin: 'project' }
        : { value: DEFAULT_VIDEO_QUALITY, origin: 'default' };

  const maxResolution: EffectiveVideoSetting<VideoMaxResolution> = options.platformEncoding
    ?.maxResolution
    ? { value: options.platformEncoding.maxResolution, origin: 'platform' }
    : options.assetEncoding?.maxResolution
      ? { value: options.assetEncoding.maxResolution, origin: 'asset' }
      : options.projectSettings?.maxResolution
        ? { value: options.projectSettings.maxResolution, origin: 'project' }
        : { value: DEFAULT_VIDEO_MAX_RESOLUTION, origin: 'default' };

  const distributionBounds = resolveVideoMaxResolutionBounds(
    maxResolution.value,
    options.referenceResolution,
  );
  const workingBounds = resolveWorkingVideoBounds(distributionBounds, options.workingHeight);
  const distributionDimensions = options.sourceDimensions
    ? fitVideoDimensions(options.sourceDimensions, distributionBounds)
    : null;
  const workingDimensions = options.sourceDimensions
    ? fitVideoDimensions(options.sourceDimensions, workingBounds)
    : null;

  return {
    quality,
    maxResolution,
    distributionBounds,
    workingBounds,
    distributionDimensions,
    workingDimensions,
  };
}

// Rough heuristic pre-encode byte ranges for VBR VP9 (audit measured ~4.2x swing
// on identical settings). Always display separately from actual cached sizes.
const VIDEO_QUALITY_HEURISTIC_KBPS_AT_1080P: Readonly<
  Record<VideoQuality, Readonly<{ minKbps: number; maxKbps: number }>>
> = Object.freeze({
  low: Object.freeze({ minKbps: 350, maxKbps: 1500 }),
  medium: Object.freeze({ minKbps: 750, maxKbps: 3200 }),
  high: Object.freeze({ minKbps: 1600, maxKbps: 6800 }),
  'very-high': Object.freeze({ minKbps: 3500, maxKbps: 14700 }),
  lossless: Object.freeze({ minKbps: 12000, maxKbps: 50400 }),
});

export function estimateVideoEncodedSizeRangeBytes(options: {
  dimensions: VideoBounds | null | undefined;
  durationMs: number | null | undefined;
  quality: VideoQuality;
}): VideoSizeEstimateRange | null {
  const { dimensions, durationMs, quality } = options;
  if (
    !dimensions ||
    !Number.isFinite(dimensions.width) ||
    !Number.isFinite(dimensions.height) ||
    dimensions.width <= 0 ||
    dimensions.height <= 0 ||
    typeof durationMs !== 'number' ||
    !Number.isFinite(durationMs) ||
    durationMs <= 0
  ) {
    return null;
  }
  const pixelScale = (dimensions.width * dimensions.height) / (1920 * 1080);
  const seconds = durationMs / 1000;
  const band = VIDEO_QUALITY_HEURISTIC_KBPS_AT_1080P[quality];
  const minBytes = Math.max(1024, Math.round(((band.minKbps * 1000) / 8) * pixelScale * seconds));
  const maxBytes = Math.max(
    minBytes,
    Math.round(((band.maxKbps * 1000) / 8) * pixelScale * seconds),
  );
  return { minBytes, maxBytes };
}

export function workingVideoBoundsKey(bounds: VideoBounds): string {
  return `${bounds.width}x${bounds.height}`;
}

export function isSameVideoEncodingSettings(
  left: VideoEncodingSettings | undefined,
  right: VideoEncodingSettings | undefined,
): boolean {
  return JSON.stringify(left ?? {}) === JSON.stringify(right ?? {});
}

export interface PlaybackMarkerLike {
  readonly id: string;
  readonly timeMs: number;
}

export interface VideoMarkerLocaleOverrideLike {
  readonly locale: string;
  readonly markers: readonly PlaybackMarkerLike[];
}

export interface ResolvedVideoMarker {
  readonly id: string;
  readonly timeMs: number;
  readonly baseTimeMs: number;
  readonly overridden: boolean;
  readonly overrideLocale: string | null;
}

export interface VideoLocaleInheritanceLike {
  readonly sourceLocale?: string;
  readonly locales?: Readonly<Record<string, { readonly parentLocale: string | null }>>;
}

/**
 * Resolve shared Video Asset Playback Markers for a locale, walking the locale
 * inheritance chain (`locale` -> `parentLocale` -> base) so per-variant timing
 * overrides take precedence while un-overridden marker names fall back to base.
 */
export function resolveVideoMarkersForLocale(
  baseMarkers: readonly PlaybackMarkerLike[] | undefined,
  overrides: readonly VideoMarkerLocaleOverrideLike[] | undefined,
  locale?: string | null,
  localization?: VideoLocaleInheritanceLike,
): ResolvedVideoMarker[] {
  const base = baseMarkers ?? [];
  if (base.length === 0) return [];
  const byLocale = new Map<string, Map<string, number>>();
  for (const entry of overrides ?? []) {
    const map = new Map<string, number>();
    for (const marker of entry.markers) map.set(marker.id, marker.timeMs);
    byLocale.set(entry.locale, map);
  }
  const chain: string[] = [];
  if (locale) {
    const visited = new Set<string>();
    let current: string | null = locale;
    while (current && !visited.has(current)) {
      visited.add(current);
      if (localization?.sourceLocale && current === localization.sourceLocale) break;
      chain.push(current);
      current = localization?.locales?.[current]?.parentLocale ?? null;
    }
  }
  return base.map((marker) => {
    for (const candidateLocale of chain) {
      const overrideTime = byLocale.get(candidateLocale)?.get(marker.id);
      if (overrideTime !== undefined) {
        return {
          id: marker.id,
          timeMs: overrideTime,
          baseTimeMs: marker.timeMs,
          overridden: true,
          overrideLocale: candidateLocale,
        };
      }
    }
    return {
      id: marker.id,
      timeMs: marker.timeMs,
      baseTimeMs: marker.timeMs,
      overridden: false,
      overrideLocale: null,
    };
  });
}

/**
 * Project a source-timeline Playback Marker into a trimmed clip `[startMs, endMs]`.
 * Returns clip-relative milliseconds (`sourceTimeMs - startMs`), or `null` if the
 * marker falls outside the active trim range.
 */
export function projectSourceMarkerToClipTime(
  sourceTimeMs: number,
  startMs: number,
  endMs: number | null | undefined,
): number | null {
  if (sourceTimeMs < startMs) return null;
  if (endMs !== null && endMs !== undefined && sourceTimeMs > endMs) return null;
  return sourceTimeMs - startMs;
}

export interface VideoTimelineDiagnostic {
  readonly severity: 'error' | 'warning';
  readonly code:
    | 'video.marker.out_of_range'
    | 'video.marker_override.missing_base'
    | 'video.marker_override.undeclared_locale'
    | 'video.marker_override.out_of_range'
    | 'video.marker.variant_out_of_range'
    | 'video.trim.out_of_range'
    | 'animation.video.source_range_out_of_range'
    | 'animation.marker.out_of_range';
  readonly path: string;
  readonly message: string;
}

export interface VideoTimelineDiagnosisProject {
  readonly assets: Readonly<
    Record<
      string,
      {
        readonly data?: {
          readonly kind?: string;
          readonly videoMarkers?: readonly PlaybackMarkerLike[];
          readonly videoMarkerOverrides?: readonly VideoMarkerLocaleOverrideLike[];
          readonly preview?: { readonly durationSeconds?: number };
        };
      }
    >
  >;
  readonly animations?: Readonly<
    Record<
      string,
      {
        readonly data?: {
          readonly motions?: readonly {
            readonly id: string;
            readonly kind: string;
            readonly video?: { readonly $ref?: { readonly id?: string } };
            readonly sourceRange?: { readonly startMs: number; readonly endMs: number };
            readonly markers?: readonly PlaybackMarkerLike[];
          }[];
        };
      }
    >
  >;
  readonly stages?: Readonly<Record<string, { readonly data?: unknown }>>;
  readonly compositions?: Readonly<Record<string, { readonly data?: unknown }>>;
  readonly rooms?: Readonly<Record<string, { readonly data?: unknown }>>;
  readonly localization?: VideoLocaleInheritanceLike & {
    readonly assets?: Readonly<
      Record<
        string,
        Readonly<
          Record<
            string,
            | { readonly useSource: true }
            | { readonly asset: { readonly $ref: { readonly id: string } } }
          >
        >
      >
    >;
  };
}

function durationMsForAsset(
  project: VideoTimelineDiagnosisProject,
  assetId: string,
  verifiedDurationMsByAssetId?: Readonly<Record<string, number | null | undefined>>,
): number | null {
  const verified = verifiedDurationMsByAssetId?.[assetId];
  if (typeof verified === 'number' && Number.isFinite(verified) && verified > 0) {
    return Math.round(verified);
  }
  const seconds = project.assets[assetId]?.data?.preview?.durationSeconds;
  if (typeof seconds === 'number' && Number.isFinite(seconds) && seconds > 0) {
    return Math.round(seconds * 1000);
  }
  return null;
}

function resolveRealizedAssetIdForLocale(
  project: VideoTimelineDiagnosisProject,
  assetId: string,
  locale: string,
): string {
  const visited = new Set<string>();
  let current: string | null = locale;
  while (current && !visited.has(current)) {
    visited.add(current);
    if (project.localization?.sourceLocale && current === project.localization.sourceLocale) {
      return assetId;
    }
    const target = project.localization?.assets?.[current]?.[assetId];
    if (target) {
      if ('useSource' in target) return assetId;
      return target.asset.$ref.id;
    }
    current = project.localization?.locales?.[current]?.parentLocale ?? null;
  }
  return assetId;
}

/** Whether a Stage placement plays the soundtrack of this file, or of an Asset it translates. */
export function isAudibleStageVideoAsset(
  project: Pick<AuthoringProject, 'stages' | 'compositions' | 'rooms' | 'localization'>,
  assetId: string,
): boolean {
  type Node = {
    visual?: { kind?: string; audio?: unknown; video?: { $ref?: { id?: string } } };
    children?: Node[];
  };
  const plays = (id: string | undefined) =>
    id !== undefined &&
    (id === assetId ||
      Object.values(project.localization?.assets ?? {}).some((targets) => {
        const target = targets[id];
        return target && 'asset' in target && target.asset.$ref.id === assetId;
      }));
  const audible = (node: Node | undefined): boolean =>
    !!node &&
    ((node.visual?.kind === 'video' &&
      node.visual.audio !== undefined &&
      plays(node.visual.video?.$ref?.id)) ||
      (node.children ?? []).some(audible));
  for (const record of [
    ...Object.values(project.stages ?? {}),
    ...Object.values(project.compositions ?? {}),
  ])
    if (((record.data as { nodes?: Node[] })?.nodes ?? []).some(audible)) return true;
  return Object.values(project.rooms ?? {}).some((room) =>
    (
      (room.data as { stages?: { inline?: { background?: Node; nodes?: Node[] } }[] })?.stages ?? []
    ).some(({ inline }) => audible(inline?.background) || (inline?.nodes ?? []).some(audible)),
  );
}

function walkStageNodesForVideoTrims(
  nodes: unknown,
  basePath: string,
  assetId: string,
  durationMs: number,
  diagnostics: VideoTimelineDiagnostic[],
): void {
  if (!Array.isArray(nodes)) return;
  for (let index = 0; index < nodes.length; index++) {
    const node = nodes[index] as
      | {
          visual?: {
            kind?: string;
            video?: { $ref?: { id?: string } };
            startMs?: number;
            endMs?: number | null;
          };
          children?: unknown;
        }
      | undefined;
    if (!node || typeof node !== 'object') continue;
    const nodePath = `${basePath}/${index}`;
    const visual = node.visual;
    if (visual?.kind === 'video' && visual.video?.$ref?.id === assetId) {
      const startMs = visual.startMs ?? 0;
      const endMs = visual.endMs ?? null;
      if (startMs >= durationMs || (endMs !== null && endMs > durationMs)) {
        diagnostics.push({
          severity: 'error',
          code: 'video.trim.out_of_range',
          path: `${nodePath}/visual`,
          message: `Direct video placement trim (${startMs}–${endMs ?? durationMs} ms) exceeds Video Asset '${assetId}' duration (${durationMs} ms).`,
        });
      }
    }
    if (Array.isArray(node.children)) {
      walkStageNodesForVideoTrims(
        node.children,
        `${nodePath}/children`,
        assetId,
        durationMs,
        diagnostics,
      );
    }
  }
}

/**
 * Diagnose repairable timeline issues for a Video Asset (out-of-range markers,
 * missing-base or out-of-range variant marker overrides, and out-of-range trims
 * on direct Stage placements and Video Animation motions).
 */
export function diagnoseVideoAssetTimelines(
  project: VideoTimelineDiagnosisProject,
  assetId: string,
  verifiedDurationMsByAssetId?: Readonly<Record<string, number | null | undefined>>,
): VideoTimelineDiagnostic[] {
  const diagnostics: VideoTimelineDiagnostic[] = [];
  const data = project.assets[assetId]?.data;
  if (!data || data.kind !== 'video') return diagnostics;

  const baseMarkers = data.videoMarkers ?? [];
  const baseMarkerIds = new Set(baseMarkers.map((marker) => marker.id));
  const baseDurationMs = durationMsForAsset(project, assetId, verifiedDurationMsByAssetId);

  if (baseDurationMs !== null) {
    baseMarkers.forEach((marker, index) => {
      if (marker.timeMs > baseDurationMs) {
        diagnostics.push({
          severity: 'error',
          code: 'video.marker.out_of_range',
          path: `/assets/${assetId}/data/videoMarkers/${index}/timeMs`,
          message: `Playback Marker '${marker.id}' (${marker.timeMs} ms) exceeds Video Asset '${assetId}' duration (${baseDurationMs} ms).`,
        });
      }
    });
  }

  const declaredLocales = project.localization?.locales
    ? new Set(Object.keys(project.localization.locales))
    : null;

  (data.videoMarkerOverrides ?? []).forEach((entry, overrideIndex) => {
    if (declaredLocales && !declaredLocales.has(entry.locale)) {
      diagnostics.push({
        severity: 'error',
        code: 'video.marker_override.undeclared_locale',
        path: `/assets/${assetId}/data/videoMarkerOverrides/${overrideIndex}/locale`,
        message: `Playback Marker override locale '${entry.locale}' is not declared in Project localization.`,
      });
    }
    const realizedAssetId = resolveRealizedAssetIdForLocale(project, assetId, entry.locale);
    const realizedDurationMs = durationMsForAsset(
      project,
      realizedAssetId,
      verifiedDurationMsByAssetId,
    );
    entry.markers.forEach((marker, markerIndex) => {
      if (!baseMarkerIds.has(marker.id)) {
        diagnostics.push({
          severity: 'error',
          code: 'video.marker_override.missing_base',
          path: `/assets/${assetId}/data/videoMarkerOverrides/${overrideIndex}/markers/${markerIndex}/id`,
          message: `Playback Marker override '${marker.id}' for locale '${entry.locale}' has no matching base Playback Marker on '${assetId}'.`,
        });
      } else if (realizedDurationMs !== null && marker.timeMs > realizedDurationMs) {
        diagnostics.push({
          severity: 'error',
          code: 'video.marker_override.out_of_range',
          path: `/assets/${assetId}/data/videoMarkerOverrides/${overrideIndex}/markers/${markerIndex}/timeMs`,
          message: `Playback Marker override '${marker.id}' (${marker.timeMs} ms) for locale '${entry.locale}' exceeds realized video duration (${realizedDurationMs} ms).`,
        });
      }
    });
  });

  // A child locale can inherit a cue from a longer parent video.
  if (declaredLocales && baseMarkers.length > 0) {
    for (const locale of declaredLocales) {
      if (locale === project.localization?.sourceLocale) continue;
      const realizedAssetId = resolveRealizedAssetIdForLocale(project, assetId, locale);
      if (realizedAssetId === assetId) continue;
      const variantDurationMs = durationMsForAsset(
        project,
        realizedAssetId,
        verifiedDurationMsByAssetId,
      );
      if (variantDurationMs === null) continue;
      const resolved = resolveVideoMarkersForLocale(
        baseMarkers,
        data.videoMarkerOverrides,
        locale,
        project.localization,
      );
      for (const marker of resolved) {
        if (marker.overrideLocale !== locale && marker.timeMs > variantDurationMs) {
          diagnostics.push({
            severity: 'error',
            code: 'video.marker.variant_out_of_range',
            path: `/assets/${assetId}/data/videoMarkers`,
            message: `Inherited Playback Marker '${marker.id}' (${marker.timeMs} ms) exceeds localized variant '${realizedAssetId}' (${locale}) duration (${variantDurationMs} ms). Add a '${locale}' override or adjust the base marker.`,
          });
        }
      }
    }
  }

  if (baseDurationMs !== null) {
    for (const [stageId, stage] of Object.entries(project.stages ?? {})) {
      const stageData = stage.data as { nodes?: unknown } | undefined;
      walkStageNodesForVideoTrims(
        stageData?.nodes,
        `/stages/${stageId}/data/nodes`,
        assetId,
        baseDurationMs,
        diagnostics,
      );
    }
    for (const [compId, comp] of Object.entries(project.compositions ?? {})) {
      const compData = comp.data as { nodes?: unknown } | undefined;
      walkStageNodesForVideoTrims(
        compData?.nodes,
        `/compositions/${compId}/data/nodes`,
        assetId,
        baseDurationMs,
        diagnostics,
      );
    }
    for (const [roomId, room] of Object.entries(project.rooms ?? {})) {
      const roomData = room.data as { stages?: { inline?: { nodes?: unknown } }[] } | undefined;
      (roomData?.stages ?? []).forEach((mount, mountIndex) => {
        if (mount?.inline?.nodes) {
          walkStageNodesForVideoTrims(
            mount.inline.nodes,
            `/rooms/${roomId}/data/stages/${mountIndex}/inline/nodes`,
            assetId,
            baseDurationMs,
            diagnostics,
          );
        }
      });
    }
    for (const [animationId, animation] of Object.entries(project.animations ?? {})) {
      (animation.data?.motions ?? []).forEach((motion, motionIndex) => {
        if (motion.kind !== 'video' || motion.video?.$ref?.id !== assetId) return;
        const motionPath = `/animations/${animationId}/data/motions/${motionIndex}`;
        let clipDurationMs = baseDurationMs;
        if (motion.sourceRange) {
          if (
            motion.sourceRange.startMs >= baseDurationMs ||
            motion.sourceRange.endMs > baseDurationMs
          ) {
            diagnostics.push({
              severity: 'error',
              code: 'animation.video.source_range_out_of_range',
              path: `${motionPath}/sourceRange`,
              message: `Video motion '${motion.id}' source range (${motion.sourceRange.startMs}–${motion.sourceRange.endMs} ms) exceeds Video Asset '${assetId}' duration (${baseDurationMs} ms).`,
            });
          }
          clipDurationMs = Math.max(0, motion.sourceRange.endMs - motion.sourceRange.startMs);
        }
        (motion.markers ?? []).forEach((marker, markerIndex) => {
          if (marker.timeMs > clipDurationMs) {
            diagnostics.push({
              severity: 'error',
              code: 'animation.marker.out_of_range',
              path: `${motionPath}/markers/${markerIndex}/timeMs`,
              message: `Animation motion marker '${marker.id}' (${marker.timeMs} ms) exceeds motion '${motion.id}' duration (${clipDurationMs} ms).`,
            });
          }
        });
      });
    }
  }

  return diagnostics;
}
