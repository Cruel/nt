import { videoDisplaySize, videoVisual } from '../stage-visual-placement';
import { formatVideoTimestamp } from '../StageVideoTransport';
import { useMemo, type ReactNode } from 'react';
import { useProjectStore } from '@/project/project-store';
import { useTranslation } from 'react-i18next';
import { Switch } from '@/components/ui/switch';
import { AcousticSettingsFields } from '../../AudioSpatialBindingFields';
import type { StageVideoAudio } from '../../../../shared/project-schema/authoring-audio';
import { Button } from '@/components/ui/button';
import { ColorField } from '@/components/ui/color-field';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import type { StageTransientScrubController } from '@/preview/use-stage-transient-scrub';
import {
  DEFAULT_VIDEO_FILTERING,
  DEFAULT_VIDEO_TRANSPARENCY,
  validateVideoPlacementData,
} from '../../../../shared/project-schema/authoring-animations';
import type { AuthoringProject } from '../../../../shared/project-schema/authoring-project';
import { imageNormalizedRectSchema } from '../../../../shared/project-schema/authoring-hotspots';
import { emptyMaterialApplication } from '../../../../shared/project-schema/authoring-material-applications';
import { resolveMaterialData } from '../../../../shared/project-schema/authoring-materials';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import { aspectPreservingBounds, type StageSpace } from '../stage-node-presets';
import { liveFields, liveMember } from './live-fields';
import { ScrubNumberField } from './ScrubNumberField';
import { StageSurfaceSourceFields } from './StageSurfaceSourceFields';
import type { SiblingOutput } from '../stage-room-contexts';
import { StageParameterControl } from './StageParameterControl';

type VisualSourceMode = 'image' | 'animation' | 'video' | 'color' | 'output';

export interface StageVisualInspectorProps {
  node: StageNodeData;
  space: StageSpace;
  project: AuthoringProject | null | undefined;
  surfaces: readonly string[];
  siblings?: readonly SiblingOutput[];
  disabled: boolean;
  canFocusRegions: boolean;
  onFocusRegions?: () => void;
  onCreateAnimationFromVideo?: () => void;
  transientScrub?: StageTransientScrubController;
  videoPreview?: ReactNode;
  videoAudioScope?: {
    collection: 'stages' | 'compositions' | 'rooms';
    recordId: string;
    pathParts: readonly string[];
  };
  onCommitPatch: (patch: Partial<StageNodeData>) => Promise<boolean>;
}

export function StageVisualInspector({
  node,
  space,
  project,
  surfaces,
  siblings = [],
  disabled,
  canFocusRegions,
  onFocusRegions,
  onCreateAnimationFromVideo,
  transientScrub,
  videoPreview,
  videoAudioScope,
  onCommitPatch,
}: StageVisualInspectorProps) {
  const { t } = useTranslation('workspace');
  const is2d = space === 'canvas-2d';
  const video = node.visual?.kind === 'video' ? node.visual : null;
  const mode: VisualSourceMode = node.visualOutput ? 'output' : (node.visual?.kind ?? 'color');

  const imageAssets = useMemo(
    () =>
      project
        ? Object.values(project.assets)
            .filter((record) => record.data.kind === 'image')
            .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))
        : [],
    [project],
  );

  const animations = useMemo(
    () =>
      project
        ? Object.values(project.animations).sort(
            (a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id),
          )
        : [],
    [project],
  );

  const videoAssets = useMemo(
    () =>
      project
        ? Object.values(project.assets)
            .filter((record) => record.data.kind === 'video')
            .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))
        : [],
    [project],
  );

  const engine2dMaterials = useMemo(
    () =>
      project
        ? Object.values(project.materials)
            .filter((record) => resolveMaterialData(project, record.id).data?.role === 'engine-2d')
            .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id))
        : [],
    [project],
  );

  const live = liveFields({
    path: '',
    data: node,
    disabled,
    transientScrub,
    onCommit: (_next, patch) => onCommitPatch(patch),
  });
  const commit = live.patch;
  const audio = video?.audio;
  const setVideoAudio = (next: StageVideoAudio | undefined) =>
    video ? commit({ visual: { ...video, audio: next } }) : Promise.resolve(false);

  const handleModeChange = (nextMode: VisualSourceMode) => {
    if (nextMode === mode) return;
    if (nextMode === 'output') {
      const source = surfaces[0] ? { surface: surfaces[0] } : siblings[0];
      if (!source) return;
      void commit({
        visual: undefined,
        visualOutput: { ...source },
        visualColor: undefined,
        visualClock: undefined,
        scrollPerSecond: undefined,
        bounds:
          node.bounds ??
          (space === 'world-3d'
            ? { x: -0.8, y: -0.45, width: 1.6, height: 0.9 }
            : { x: -160, y: -90, width: 320, height: 180 }),
      });
      return;
    }
    if (nextMode === 'color') {
      void commit({
        visual: undefined,
        visualOutput: undefined,
        sourceUv: undefined,
        visualColor: node.visualColor ?? '#5b8def',
        bounds:
          node.bounds ??
          (space === 'world-3d'
            ? { x: -0.5, y: -0.5, width: 1, height: 1 }
            : { x: -128, y: -128, width: 256, height: 256 }),
      });
      return;
    }
    if (nextMode === 'image') {
      const first = imageAssets[0];
      if (!first) return;
      const dims = first.data.kind === 'image' ? first.data.imageMetadata : null;
      void commit({
        visualOutput: undefined,
        visual: { kind: 'image', image: { $ref: { collection: 'assets', id: first.id } } },
        bounds:
          node.bounds ??
          aspectPreservingBounds(dims, space, project?.settings.display.referenceResolution),
      });
      return;
    }
    if (nextMode === 'animation') {
      const first = animations[0];
      if (!first) return;
      void commit({
        visualOutput: undefined,
        visual: {
          kind: 'animation',
          animation: { $ref: { collection: 'animations', id: first.id } },
          motionId: null,
          playback: null,
        },
        bounds:
          node.bounds ??
          aspectPreservingBounds(
            first.data.canvas,
            space,
            project?.settings.display.referenceResolution,
          ),
      });
      return;
    }
    if (nextMode === 'video') {
      const first = videoAssets[0];
      if (!first) return;
      void (async () => {
        const dimensions = node.bounds
          ? undefined
          : await videoDisplaySize(useProjectStore.getState().projectSessionId, first.id);
        await commit({
          visualOutput: undefined,
          visual: videoVisual(first.id),
          bounds:
            node.bounds ??
            aspectPreservingBounds(
              dimensions,
              space,
              project?.settings.display.referenceResolution,
            ),
        });
      })();
    }
  };

  const selectedAnimation =
    node.visual?.kind === 'animation'
      ? project?.animations[node.visual.animation.$ref.id]?.data
      : undefined;

  // The binding replaces the whole source, so its authored parts wait until it is removed.
  const sourceDisabled = disabled || node.bindings?.['visual.source'] !== undefined;
  const visualResourceLabel = (visual: NonNullable<StageNodeData['visual']>) =>
    visual.kind === 'image'
      ? (project?.assets[visual.image.$ref.id]?.label ?? visual.image.$ref.id)
      : visual.kind === 'animation'
        ? (project?.animations[visual.animation.$ref.id]?.label ?? visual.animation.$ref.id)
        : (project?.assets[visual.video.$ref.id]?.label ?? visual.video.$ref.id);
  const color = live.field('visualColor', '');
  const tintLabel = t(
    mode === 'color' ? 'stageInspector.visual.color' : 'stageInspector.visual.tint',
  );
  const updateSourceUv = (
    next: NonNullable<StageNodeData['sourceUv']>,
  ): Promise<boolean> | undefined => {
    if (!imageNormalizedRectSchema.safeParse(next).success) return undefined;
    return commit({ sourceUv: next });
  };

  return (
    <div className="space-y-2">
      <StageParameterControl
        path="visual.source"
        label={t('stageInspector.visual.sourceKind')}
        value={node.visual}
      >
        {({ value: shown, readOnly }) => (
          <>
            <label className="flex items-center justify-between gap-2">
              <span className="text-[11px] text-muted-foreground">
                {t('stageInspector.visual.sourceKind')}
              </span>
              <select
                aria-label={t('stageInspector.visual.sourceKind')}
                value={shown?.kind ?? mode}
                disabled={disabled || readOnly}
                onChange={(event) =>
                  handleModeChange(event.currentTarget.value as VisualSourceMode)
                }
                className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
              >
                <option value="image" disabled={imageAssets.length === 0 && mode !== 'image'}>
                  {t('stageInspector.visual.kindImage')}
                </option>
                <option
                  value="animation"
                  disabled={animations.length === 0 && mode !== 'animation'}
                >
                  {t('stageInspector.visual.kindAnimation')}
                </option>
                <option value="video" disabled={videoAssets.length === 0 && mode !== 'video'}>
                  {t('stageInspector.visual.kindVideo')}
                </option>
                <option value="color">{t('stageInspector.visual.kindColor')}</option>
                <option
                  value="output"
                  disabled={surfaces.length + siblings.length === 0 && mode !== 'output'}
                >
                  {t('stageInspector.visual.kindOutput')}
                </option>
              </select>
            </label>
            {readOnly && shown ? <p className="truncate">{visualResourceLabel(shown)}</p> : null}
          </>
        )}
      </StageParameterControl>

      {mode === 'output' ? (
        <StageSurfaceSourceFields
          value={node.visualOutput}
          surfaces={surfaces}
          siblings={siblings}
          disabled={disabled}
          onChange={(visualOutput) => void commit({ visualOutput })}
        />
      ) : null}

      {mode === 'image' && node.visual?.kind === 'image' ? (
        <label className="block space-y-1">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.visual.imageAsset')}
          </span>
          <select
            aria-label={t('stageInspector.visual.imageAsset')}
            value={node.visual.image.$ref.id}
            disabled={sourceDisabled}
            onChange={(event) => {
              const id = event.currentTarget.value;
              if (!id) return;
              void commit({
                visual: { kind: 'image', image: { $ref: { collection: 'assets', id } } },
              });
            }}
            className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
          >
            {!imageAssets.some(
              (item) => node.visual?.kind === 'image' && item.id === node.visual.image.$ref.id,
            ) ? (
              <option value={node.visual.image.$ref.id}>{node.visual.image.$ref.id}</option>
            ) : null}
            {imageAssets.map((record) => (
              <option key={record.id} value={record.id}>
                {record.label}
              </option>
            ))}
          </select>
        </label>
      ) : null}

      {video ? (
        <label className="block space-y-1">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.visual.videoAsset')}
          </span>
          <select
            aria-label={t('stageInspector.visual.videoAsset')}
            className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
            value={video.video.$ref.id}
            disabled={disabled}
            onChange={(event) => {
              if (node.visual?.kind === 'video')
                void commit({
                  visual: {
                    ...node.visual,
                    video: { $ref: { collection: 'assets', id: event.currentTarget.value } },
                  },
                });
            }}
          >
            {videoAssets.map((record) => (
              <option key={record.id} value={record.id}>
                {record.label}
              </option>
            ))}
          </select>
        </label>
      ) : null}
      {video ? (
        <div className="space-y-1">
          {videoPreview}
          <ScrubNumberField
            label={t('stageInspector.visual.videoStart')}
            value={video.startMs}
            min={0}
            max={video.endMs === null ? undefined : video.endMs - 1}
            step={1}
            precision={0}
            disabled={disabled}
            onCommit={(startMs) => commit({ visual: { ...video, startMs } })}
          />
          <label className="flex items-center justify-between gap-2 text-xs">
            <span>{t('stageInspector.visual.videoEnd')}</span>
            <input
              key={JSON.stringify([node.id, video.endMs])}
              className="h-6 min-w-0 rounded border border-input bg-background px-1.5"
              type="number"
              min={video.startMs + 1}
              step={1}
              disabled={disabled}
              defaultValue={video.endMs ?? ''}
              onKeyDown={(event) => {
                if (event.key === 'Enter') event.currentTarget.blur();
                if (event.key === 'Escape') {
                  event.currentTarget.value = String(video.endMs ?? '');
                  event.currentTarget.blur();
                }
              }}
              onBlur={(event) => {
                const input = event.currentTarget;
                const endMs = input.value === '' ? null : input.valueAsNumber;
                if (!input.validity.valid) input.value = String(video.endMs ?? '');
                else if (endMs !== video.endMs) void commit({ visual: { ...video, endMs } });
              }}
            />
          </label>
          {(() => {
            const asset = project?.assets[video.video.$ref.id]?.data;
            const durationSeconds =
              asset?.kind === 'video' ? asset.preview?.durationSeconds : undefined;
            const sourceDurationMs =
              typeof durationSeconds === 'number' &&
              Number.isFinite(durationSeconds) &&
              durationSeconds > 0
                ? Math.round(durationSeconds * 1000)
                : null;
            const effectiveEndMs = video.endMs ?? sourceDurationMs;
            if (effectiveEndMs === null || effectiveEndMs <= video.startMs) return null;
            return (
              <div className="text-[11px] tabular-nums text-muted-foreground">
                {t('stageInspector.visual.videoTrimSummary', {
                  duration: formatVideoTimestamp(effectiveEndMs - video.startMs),
                  start: formatVideoTimestamp(video.startMs),
                  end: formatVideoTimestamp(effectiveEndMs),
                })}
              </div>
            );
          })()}
          <ScrubNumberField
            label={t('stageInspector.visual.videoSpeed')}
            value={video.speed}
            min={0.001}
            step={0.1}
            disabled={disabled}
            onCommit={(speed) => commit({ visual: { ...video, speed } })}
          />
          {(['autoplay', 'loop'] as const).map((field) => (
            <label key={field} className="flex items-center justify-between gap-2">
              <span>
                {t(
                  field === 'loop'
                    ? 'stageInspector.visual.videoLoop'
                    : 'stageInspector.visual.videoAutoplay',
                )}
              </span>
              <input
                type="checkbox"
                disabled={disabled}
                checked={video[field]}
                onChange={(event) => {
                  void commit({
                    visual: { ...video, [field]: event.currentTarget.checked },
                  });
                }}
              />
            </label>
          ))}
          <label className="flex items-center justify-between gap-2">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.visual.videoTransparency')}
            </span>
            <select
              aria-label={t('stageInspector.visual.videoTransparency')}
              value={(video.transparency ?? DEFAULT_VIDEO_TRANSPARENCY).mode}
              disabled={disabled}
              onChange={(event) => {
                const mode = event.currentTarget.value as 'auto' | 'opaque' | 'external-mask';
                if (mode === 'external-mask') {
                  const firstMask = imageAssets[0] ?? videoAssets[0];
                  if (!firstMask) return;
                  void commit({
                    visual: {
                      ...video,
                      transparency: {
                        mode: 'external-mask',
                        mask: { $ref: { collection: 'assets', id: firstMask.id } },
                      },
                    },
                  });
                  return;
                }
                void commit({
                  visual: { ...video, transparency: { mode } },
                });
              }}
              className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
            >
              <option value="auto">{t('stageInspector.visual.videoTransparencyAuto')}</option>
              <option value="opaque">{t('stageInspector.visual.videoTransparencyOpaque')}</option>
              <option value="external-mask">
                {t('stageInspector.visual.videoTransparencyExternalMask')}
              </option>
            </select>
          </label>
          {(video.transparency ?? DEFAULT_VIDEO_TRANSPARENCY).mode === 'external-mask' &&
          video.transparency?.mode === 'external-mask' ? (
            <div className="space-y-1">
              <label className="flex items-center justify-between gap-2">
                <span className="text-[11px] text-muted-foreground">
                  {t('stageInspector.visual.videoMaskAsset')}
                </span>
                <select
                  aria-label={t('stageInspector.visual.videoMaskAsset')}
                  value={video.transparency.mask.$ref.id}
                  disabled={disabled}
                  onChange={(event) => {
                    const maskId = event.currentTarget.value;
                    if (!maskId) return;
                    void commit({
                      visual: {
                        ...video,
                        transparency: {
                          mode: 'external-mask',
                          mask: { $ref: { collection: 'assets', id: maskId } },
                        },
                      },
                    });
                  }}
                  className="h-6 max-w-[160px] rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
                >
                  {[...imageAssets, ...videoAssets].map((record) => (
                    <option key={record.id} value={record.id}>
                      {record.label}
                    </option>
                  ))}
                </select>
              </label>
              {project
                ? validateVideoPlacementData(project, video, '/visual').map((diag) => (
                    <div key={`${diag.code}:${diag.path}`} className="text-[11px] text-destructive">
                      {diag.message}
                    </div>
                  ))
                : null}
            </div>
          ) : null}
          <label className="flex items-center justify-between gap-2">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.visual.videoFiltering')}
            </span>
            <select
              aria-label={t('stageInspector.visual.videoFiltering')}
              value={video.filtering ?? DEFAULT_VIDEO_FILTERING}
              disabled={disabled}
              onChange={(event) => {
                const filtering = event.currentTarget.value as 'linear' | 'nearest';
                void commit({
                  visual: { ...video, filtering },
                });
              }}
              className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
            >
              <option value="linear">{t('stageInspector.visual.videoFilteringLinear')}</option>
              <option value="nearest">{t('stageInspector.visual.videoFilteringNearest')}</option>
            </select>
          </label>
          <fieldset data-workbench-anchor="visual.audio" className="space-y-1">
            <label className="flex items-center justify-between gap-2">
              {t('stageInspector.visual.enableAudio')}
              <Switch
                checked={audio !== undefined}
                disabled={disabled}
                onCheckedChange={(enabled) => void setVideoAudio(enabled ? {} : undefined)}
              />
            </label>
            <ScrubNumberField
              label={t('stageInspector.visual.audioVolume')}
              value={audio?.volume ?? 1}
              min={0}
              max={1}
              step={0.01}
              disabled={disabled || !audio}
              onCommit={(volume) => setVideoAudio({ ...audio, volume })}
            />
            <label className="flex items-center justify-between gap-2">
              {t('stageInspector.visual.spatializeAudio')}
              <Switch
                checked={audio?.mode !== undefined}
                disabled={disabled || !audio}
                onCheckedChange={(spatialize) =>
                  void setVideoAudio({
                    volume: audio?.volume,
                    mode: spatialize ? (is2d ? 'pan' : 'spatial') : undefined,
                  })
                }
              />
            </label>
            {audio ? (
              <>
                {!is2d && audio.mode ? (
                  <label className="flex items-center justify-between gap-2">
                    {t('stageInspector.visual.audioMode')}
                    <select
                      value={audio.mode}
                      disabled={disabled}
                      onChange={(event) =>
                        void setVideoAudio({
                          volume: audio.volume,
                          mode: event.currentTarget.value === 'spatial' ? 'spatial' : 'pan',
                        })
                      }
                    >
                      <option value="spatial">{t('stageInspector.visual.audioSpatial')}</option>
                      <option value="pan">{t('stageInspector.visual.audioPan')}</option>
                    </select>
                  </label>
                ) : null}
                {!is2d && audio.mode === 'spatial' && videoAudioScope ? (
                  <AcousticSettingsFields
                    {...videoAudioScope}
                    value={audio}
                    disabled={disabled}
                    onChange={(patch) => void setVideoAudio({ ...audio, ...patch })}
                  />
                ) : null}
                <p className="text-[11px] text-muted-foreground">
                  {t('stageInspector.visual.audioPlaybackHelp')}
                </p>
                {audio.mode && is2d ? (
                  <p className="text-[11px] text-muted-foreground">
                    {t('stageInspector.visual.audioCanvasHelp')}
                  </p>
                ) : null}
              </>
            ) : null}
          </fieldset>
          {onCreateAnimationFromVideo ? (
            <Button
              type="button"
              size="sm"
              variant="outline"
              className="mt-1 w-full"
              disabled={disabled}
              onClick={onCreateAnimationFromVideo}
            >
              {t('stageInspector.visual.createAnimationFromVideo')}
            </Button>
          ) : null}
        </div>
      ) : null}
      {mode === 'animation' && node.visual?.kind === 'animation' ? (
        <>
          {videoPreview}
          <label className="block space-y-1">
            <span className="text-[11px] text-muted-foreground">
              {t('stageInspector.visual.animationAsset')}
            </span>
            <select
              aria-label={t('stageInspector.visual.animationAsset')}
              value={node.visual.animation.$ref.id}
              disabled={sourceDisabled}
              onChange={(event) => {
                const id = event.currentTarget.value;
                if (!id) return;
                void commit({
                  visual: {
                    kind: 'animation',
                    animation: { $ref: { collection: 'animations', id } },
                    motionId: null,
                    playback: node.visual?.kind === 'animation' ? node.visual.playback : null,
                  },
                });
              }}
              className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
            >
              {animations.map((record) => (
                <option key={record.id} value={record.id}>
                  {record.label}
                </option>
              ))}
            </select>
          </label>

          {selectedAnimation && selectedAnimation.motions.length > 0 ? (
            <label className="flex items-center justify-between gap-2">
              <span className="text-[11px] text-muted-foreground">
                {t('stageInspector.visual.motion')}
              </span>
              <select
                aria-label={t('stageInspector.visual.motion')}
                value={node.visual.motionId ?? ''}
                disabled={sourceDisabled}
                onChange={(event) => {
                  if (node.visual?.kind !== 'animation') return;
                  const motionId = event.currentTarget.value || null;
                  void commit({
                    visual: { ...node.visual, motionId },
                  });
                }}
                className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
              >
                <option value="">
                  {t('stageInspector.visual.defaultMotion', {
                    id: selectedAnimation.defaultMotionId,
                  })}
                </option>
                {selectedAnimation.motions.map((motion) => (
                  <option key={motion.id} value={motion.id}>
                    {motion.id}
                  </option>
                ))}
              </select>
            </label>
          ) : null}
        </>
      ) : null}

      <StageParameterControl path="visual.tint" label={tintLabel} value={node.visualColor}>
        {({ value: shown, readOnly }) => (
          <div className="space-y-1">
            <div className="text-[11px] text-muted-foreground">{tintLabel}</div>
            <ColorField
              ariaLabel={tintLabel}
              disabled={color.disabled || readOnly}
              onScrub={color.onScrub}
              onScrubCancel={color.onScrubCancel}
              value={shown ?? null}
              placeholder={t('stageInspector.visual.noTint')}
              clearable={Boolean(node.visual || node.materialApplication)}
              compact
              onValueChange={(next) => {
                if (!next && !node.visual && !node.materialApplication) return undefined;
                return commit({ visualColor: next ?? undefined });
              }}
            />
          </div>
        )}
      </StageParameterControl>

      <ScrubNumberField
        label={t('stageInspector.visual.opacity')}
        min={0}
        max={1}
        step={0.01}
        precision={3}
        {...live.field('visualOpacity', 1)}
        onCommit={(visualOpacity) =>
          commit({ visualOpacity: visualOpacity === 1 ? undefined : visualOpacity })
        }
      />

      <div className="space-y-1">
        <div className="flex items-center justify-between">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.visual.bounds')}
          </span>
          {node.bounds ? (
            <Button
              type="button"
              size="xs"
              variant="ghost"
              disabled={disabled}
              onClick={() => void commit({ bounds: undefined })}
            >
              {t('stageInspector.layering2d.clear')}
            </Button>
          ) : (
            <Button
              type="button"
              size="xs"
              variant="outline"
              disabled={disabled}
              onClick={() =>
                void commit({
                  bounds:
                    space === 'world-3d'
                      ? { x: -0.5, y: -0.5, width: 1, height: 1 }
                      : { x: -128, y: -128, width: 256, height: 256 },
                })
              }
            >
              {t('stageInspector.layering2d.addBounds')}
            </Button>
          )}
        </div>
        {node.bounds ? (
          <div className="grid grid-cols-2 gap-1">
            <ScrubNumberField
              label="X"
              ariaLabel={t('stageInspector.visual.boundsX')}
              step={is2d ? 1 : 0.05}
              {...liveMember(live.field('bounds', node.bounds), 'x')}
            />
            <ScrubNumberField
              label="Y"
              ariaLabel={t('stageInspector.visual.boundsY')}
              step={is2d ? 1 : 0.05}
              {...liveMember(live.field('bounds', node.bounds), 'y')}
            />
            <ScrubNumberField
              label="W"
              ariaLabel={t('stageInspector.visual.boundsWidth')}
              min={0.001}
              step={is2d ? 1 : 0.05}
              {...liveMember(live.field('bounds', node.bounds), 'width')}
            />
            <ScrubNumberField
              label="H"
              ariaLabel={t('stageInspector.visual.boundsHeight')}
              min={0.001}
              step={is2d ? 1 : 0.05}
              {...liveMember(live.field('bounds', node.bounds), 'height')}
            />
          </div>
        ) : null}
      </div>

      <div className="space-y-1">
        <div className="flex items-center justify-between">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.visual.sourceUv')}
          </span>
          {node.sourceUv ? (
            <Button
              type="button"
              size="xs"
              variant="ghost"
              disabled={disabled}
              onClick={() => void commit({ sourceUv: undefined })}
            >
              {t('stageInspector.layering2d.clear')}
            </Button>
          ) : (
            <Button
              type="button"
              size="xs"
              variant="outline"
              disabled={disabled}
              onClick={() => void commit({ sourceUv: { x: 0, y: 0, width: 1, height: 1 } })}
            >
              {t('stageInspector.visual.addSourceUv')}
            </Button>
          )}
        </div>
        {node.sourceUv ? (
          <div className="grid grid-cols-2 gap-1">
            <ScrubNumberField
              label="X"
              ariaLabel={t('stageInspector.visual.sourceUvX')}
              min={0}
              max={Math.max(0, 1 - node.sourceUv.width)}
              step={0.01}
              {...liveMember(live.field('sourceUv', node.sourceUv), 'x')}
              onCommit={(x) => updateSourceUv({ ...node.sourceUv!, x })}
            />
            <ScrubNumberField
              label="Y"
              ariaLabel={t('stageInspector.visual.sourceUvY')}
              min={0}
              max={Math.max(0, 1 - node.sourceUv.height)}
              step={0.01}
              {...liveMember(live.field('sourceUv', node.sourceUv), 'y')}
              onCommit={(y) => updateSourceUv({ ...node.sourceUv!, y })}
            />
            <ScrubNumberField
              label="W"
              ariaLabel={t('stageInspector.visual.sourceUvWidth')}
              min={0.001}
              max={1 - node.sourceUv.x}
              step={0.01}
              {...liveMember(live.field('sourceUv', node.sourceUv), 'width')}
              onCommit={(width) => updateSourceUv({ ...node.sourceUv!, width })}
            />
            <ScrubNumberField
              label="H"
              ariaLabel={t('stageInspector.visual.sourceUvHeight')}
              min={0.001}
              max={1 - node.sourceUv.y}
              step={0.01}
              {...liveMember(live.field('sourceUv', node.sourceUv), 'height')}
              onCommit={(height) => updateSourceUv({ ...node.sourceUv!, height })}
            />
          </div>
        ) : null}
      </div>

      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.visual.clock')}
        </span>
        <select
          aria-label={t('stageInspector.visual.clock')}
          value={node.visualClock ?? 'gameplay'}
          disabled={disabled}
          onChange={(event) => {
            const value = event.currentTarget.value as 'gameplay' | 'unscaled-presentation';
            void commit({ visualClock: value === 'gameplay' ? undefined : value });
          }}
          className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          <option value="gameplay">{t('stageInspector.visual.clockGameplay')}</option>
          <option value="unscaled-presentation">
            {t('stageInspector.visual.clockPresentation')}
          </option>
        </select>
      </label>

      <div className="space-y-1">
        <div className="flex items-center justify-between">
          <span className="text-[11px] text-muted-foreground">
            {t('stageInspector.visual.scrollPerSecond')}
          </span>
          {node.scrollPerSecond ? (
            <Button
              type="button"
              size="xs"
              variant="ghost"
              disabled={disabled}
              onClick={() => void commit({ scrollPerSecond: undefined })}
            >
              {t('stageInspector.layering2d.clear')}
            </Button>
          ) : (
            <Button
              type="button"
              size="xs"
              variant="outline"
              disabled={disabled}
              onClick={() => void commit({ scrollPerSecond: [0, 0] })}
            >
              {t('stageInspector.visual.addScroll')}
            </Button>
          )}
        </div>
        {node.scrollPerSecond ? (
          <div className="grid grid-cols-2 gap-1">
            <ScrubNumberField
              axis="x"
              ariaLabel={t('stageInspector.visual.scrollU')}
              step={0.05}
              {...liveMember(live.field('scrollPerSecond', node.scrollPerSecond), 0)}
            />
            <ScrubNumberField
              axis="y"
              ariaLabel={t('stageInspector.visual.scrollV')}
              step={0.05}
              {...liveMember(live.field('scrollPerSecond', node.scrollPerSecond), 1)}
            />
          </div>
        ) : null}
      </div>

      {is2d && project ? (
        <div className="space-y-1.5">
          <StageParameterControl
            path="materialApplication.material"
            label={t('stageInspector.visual.material')}
            value={node.materialApplication?.material}
          >
            {({ value, readOnly }) => (
              <label className="block space-y-1">
                <span className="text-[11px] text-muted-foreground">
                  {t('stageInspector.visual.material')}
                </span>
                <select
                  aria-label={t('stageInspector.visual.material')}
                  value={value?.$ref.id ?? ''}
                  disabled={disabled || readOnly}
                  onChange={(event) => {
                    const id = event.currentTarget.value;
                    void commit({
                      materialApplication: id
                        ? node.materialApplication
                          ? {
                              ...node.materialApplication,
                              material: { $ref: { collection: 'materials', id } },
                            }
                          : emptyMaterialApplication(id)
                        : undefined,
                    });
                  }}
                  className="block h-6 w-full rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
                >
                  <option value="">{t('stageInspector.layering2d.noMaterial')}</option>
                  {engine2dMaterials.map((record) => (
                    <option key={record.id} value={record.id}>
                      {record.label}
                    </option>
                  ))}
                </select>
              </label>
            )}
          </StageParameterControl>
          {node.materialApplication ? (
            <fieldset disabled={disabled} className="min-w-0">
              <MaterialApplicationEditor
                project={project}
                value={node.materialApplication}
                expectedRole="engine-2d"
                hideMaterialSelector
                bindingPath="materialApplication"
                overrideLabel={t('stageInspector.visual.material')}
                onChange={(application) => {
                  if (!disabled && application) {
                    void commit({ materialApplication: application });
                  }
                }}
              />
            </fieldset>
          ) : null}
        </div>
      ) : null}

      {canFocusRegions && onFocusRegions ? (
        <div className="pt-1">
          <Button
            type="button"
            size="xs"
            variant="outline"
            className="w-full"
            onClick={onFocusRegions}
          >
            {t('hotspots.focus.editRegions')}
          </Button>
        </div>
      ) : null}
    </div>
  );
}
