import { useEffect, useMemo, useRef, useState } from 'react';
import { Pause, Play, SkipBack, SkipForward, Square } from 'lucide-react';
import { useTranslation } from 'react-i18next';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { useFocusedPreviewSampleTime } from '@/preview/use-focused-preview-sample-time';
import { useVideoPreparation } from '@/video/useVideoPreparation';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';

const DEFAULT_FRAME_STEP_MS = 33;

export function formatVideoTimestamp(ms: number): string {
  const clamped = Math.max(0, Math.round(ms));
  const totalSeconds = Math.floor(clamped / 1000);
  const minutes = Math.floor(totalSeconds / 60);
  const seconds = totalSeconds % 60;
  const millis = clamped % 1000;
  return `${minutes}:${String(seconds).padStart(2, '0')}.${String(millis).padStart(3, '0')}`;
}

export interface SelectedStageVideoInfo {
  nodePath: string[];
  nodeId: string;
  assetId: string;
  startMs: number;
  endMs: number | null;
  sourceDurationMs: number | null;
}

export function resolveSelectedStageVideo(
  project: AuthoringProject | null | undefined,
  node: StageNodeData | undefined,
  nodePath: readonly string[] | undefined,
): SelectedStageVideoInfo | null {
  if (!project || !node || !nodePath?.length || !node.visual) return null;
  if (node.visual.kind === 'video') {
    const assetId = node.visual.video.$ref.id;
    const asset = project.assets[assetId]?.data;
    const durationSeconds = asset?.kind === 'video' ? asset.preview?.durationSeconds : undefined;
    const sourceDurationMs =
      typeof durationSeconds === 'number' && Number.isFinite(durationSeconds) && durationSeconds > 0
        ? Math.round(durationSeconds * 1000)
        : null;
    return {
      nodePath: [...nodePath],
      nodeId: node.id,
      assetId,
      startMs: node.visual.startMs,
      endMs: node.visual.endMs,
      sourceDurationMs,
    };
  }
  if (node.visual.kind === 'animation') {
    const animation = project.animations[node.visual.animation.$ref.id]?.data;
    if (!animation) return null;
    const motionId = node.visual.motionId ?? animation.defaultMotionId;
    const motion = animation.motions.find((entry) => entry.id === motionId);
    if (!motion || motion.kind !== 'video') return null;
    const assetId = motion.video.$ref.id;
    const asset = project.assets[assetId]?.data;
    const durationSeconds = asset?.kind === 'video' ? asset.preview?.durationSeconds : undefined;
    const sourceDurationMs =
      typeof durationSeconds === 'number' && Number.isFinite(durationSeconds) && durationSeconds > 0
        ? Math.round(durationSeconds * 1000)
        : null;
    return {
      nodePath: [...nodePath],
      nodeId: node.id,
      assetId,
      startMs: motion.sourceRange?.startMs ?? 0,
      endMs: motion.sourceRange?.endMs ?? null,
      sourceDurationMs,
    };
  }
  return null;
}

export function clampClipTimeMs(timeMs: number, clipDurationMs: number): number {
  if (clipDurationMs <= 0) return 0;
  return Math.max(0, Math.min(clipDurationMs, Math.round(timeMs)));
}

export function stepVideoFrameMs(
  currentMs: number,
  direction: -1 | 1,
  clipDurationMs: number,
  frameStepMs = DEFAULT_FRAME_STEP_MS,
): number {
  if (clipDurationMs <= 0) return 0;
  return clampClipTimeMs(
    currentMs + direction * Math.max(1, Math.round(frameStepMs)),
    clipDurationMs,
  );
}

export function StageVideoTransport({
  project,
  projectSessionId,
  selectedNode,
  selectedNodePath,
  lease,
  generation,
  onError,
}: {
  project: AuthoringProject | null | undefined;
  projectSessionId: string | null | undefined;
  selectedNode: StageNodeData | undefined;
  selectedNodePath: readonly string[] | undefined;
  lease: PreviewHostLease | null;
  generation: number | undefined;
  onError: (message: string) => void;
}) {
  const { t } = useTranslation('workspace');
  const selectedVideo = useMemo(
    () => resolveSelectedStageVideo(project, selectedNode, selectedNodePath),
    [project, selectedNode, selectedNodePath],
  );
  const selectedKey = selectedVideo ? JSON.stringify(selectedVideo.nodePath) : '';
  const assetContentHash = selectedVideo
    ? project?.assets[selectedVideo.assetId]?.data.contentHash
    : undefined;
  const preparation = useVideoPreparation(
    projectSessionId ?? null,
    selectedVideo?.assetId,
    Boolean(selectedVideo),
    false,
    assetContentHash,
  );

  const sourceDurationMs =
    preparation.status?.endpointMs ??
    selectedVideo?.sourceDurationMs ??
    selectedVideo?.endMs ??
    1000;
  const startMs = selectedVideo?.startMs ?? 0;
  const effectiveEndMs =
    selectedVideo?.endMs !== null && selectedVideo?.endMs !== undefined
      ? selectedVideo.endMs
      : Math.max(startMs, sourceDurationMs);
  const clipDurationMs = Math.max(0, effectiveEndMs - startMs);

  const [playAll, setPlayAll] = useState(false);
  const [playing, setPlaying] = useState(false);
  const [positionMs, setPositionMs] = useState(0);
  const [hasScrubbedSelected, setHasScrubbedSelected] = useState(false);

  const positionRef = useRef(positionMs);
  positionRef.current = positionMs;

  // Reset selected-video transport when switching nodes without mutating authored data.
  useEffect(() => {
    setPlaying(false);
    setPositionMs(0);
    setHasScrubbedSelected(false);
  }, [selectedKey]);

  // Clamp position inside updated trim boundaries.
  useEffect(() => {
    setPositionMs((current) => clampClipTimeMs(current, clipDurationMs));
  }, [clipDurationMs, startMs, effectiveEndMs]);

  useEffect(() => {
    if (!playing || playAll || !selectedVideo || !lease || !generation || clipDurationMs <= 0) {
      return;
    }
    let frame = 0;
    const started = performance.now();
    const offset = positionRef.current;
    const tick = (now: number) => {
      const elapsed = Math.max(0, Math.round(now - started + offset));
      const next = Math.min(clipDurationMs, elapsed);
      setPositionMs(next);
      if (elapsed >= clipDurationMs) {
        setPlaying(false);
      } else {
        frame = requestAnimationFrame(tick);
      }
    };
    frame = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(frame);
  }, [playing, playAll, selectedVideo, lease, generation, clipDurationMs]);

  const clampedPositionMs = clampClipTimeMs(positionMs, clipDurationMs);
  const sampleTimeMs: number | null = playAll
    ? null
    : selectedVideo && (playing || hasScrubbedSelected)
      ? clampedPositionMs
      : 0;
  const targetNodePath =
    !playAll && selectedVideo && (playing || hasScrubbedSelected)
      ? selectedVideo.nodePath
      : undefined;

  useFocusedPreviewSampleTime(lease, generation, sampleTimeMs, onError, targetNodePath);

  const disabled = !lease || !generation;
  const sourceTimeMs = startMs + clampedPositionMs;

  return (
    <div
      className="flex flex-wrap items-center gap-2 border-b bg-muted/15 px-2.5 py-1 text-xs"
      role="region"
      aria-label={t('stageVideoTransport.label')}
    >
      <button
        type="button"
        disabled={disabled}
        aria-pressed={playAll}
        className="inline-flex items-center gap-1 rounded px-2 py-0.5 font-medium hover:bg-muted aria-pressed:bg-accent aria-pressed:text-accent-foreground disabled:opacity-50"
        onClick={() => {
          setPlaying(false);
          setPlayAll((value) => !value);
        }}
      >
        {playAll ? <Square className="size-3" /> : <Play className="size-3" />}
        <span>{playAll ? t('stageVideoTransport.stopAll') : t('stageVideoTransport.playAll')}</span>
      </button>

      {selectedVideo ? (
        <>
          <div aria-hidden="true" className="h-3.5 w-px shrink-0 bg-border" />
          <button
            type="button"
            disabled={disabled || clipDurationMs <= 0}
            aria-label={playing ? t('stageVideoTransport.pause') : t('stageVideoTransport.play')}
            className="inline-flex items-center gap-1 rounded px-2 py-0.5 hover:bg-muted disabled:opacity-50"
            onClick={() => {
              setPlayAll(false);
              setHasScrubbedSelected(true);
              if (!playing && clampedPositionMs >= clipDurationMs) {
                positionRef.current = 0;
                setPositionMs(0);
              }
              setPlaying((value) => !value);
            }}
          >
            {playing ? <Pause className="size-3" /> : <Play className="size-3" />}
            <span>{playing ? t('stageVideoTransport.pause') : t('stageVideoTransport.play')}</span>
          </button>

          <button
            type="button"
            disabled={disabled || clampedPositionMs <= 0}
            aria-label={t('stageVideoTransport.stepBack')}
            title={t('stageVideoTransport.stepBack')}
            className="inline-flex items-center justify-center rounded p-1 hover:bg-muted disabled:opacity-50"
            onClick={() => {
              setPlayAll(false);
              setPlaying(false);
              setHasScrubbedSelected(true);
              setPositionMs((current) => stepVideoFrameMs(current, -1, clipDurationMs));
            }}
          >
            <SkipBack className="size-3" />
          </button>

          <button
            type="button"
            disabled={disabled || clampedPositionMs >= clipDurationMs}
            aria-label={t('stageVideoTransport.stepForward')}
            title={t('stageVideoTransport.stepForward')}
            className="inline-flex items-center justify-center rounded p-1 hover:bg-muted disabled:opacity-50"
            onClick={() => {
              setPlayAll(false);
              setPlaying(false);
              setHasScrubbedSelected(true);
              setPositionMs((current) => stepVideoFrameMs(current, 1, clipDurationMs));
            }}
          >
            <SkipForward className="size-3" />
          </button>

          <input
            aria-label={t('stageVideoTransport.scrub')}
            type="range"
            className="min-w-24 flex-1"
            min={0}
            max={Math.max(1, clipDurationMs)}
            step={1}
            value={clampedPositionMs}
            disabled={disabled || clipDurationMs <= 0}
            onChange={(event) => {
              const next = clampClipTimeMs(event.currentTarget.valueAsNumber, clipDurationMs);
              setPlayAll(false);
              setPlaying(false);
              setHasScrubbedSelected(true);
              setPositionMs(next);
            }}
          />

          <span
            className="tabular-nums text-foreground"
            aria-label={t('stageVideoTransport.clipTimeLabel')}
          >
            {t('stageVideoTransport.clipTime', {
              current: formatVideoTimestamp(clampedPositionMs),
              duration: formatVideoTimestamp(clipDurationMs),
            })}
          </span>
          <span
            className="tabular-nums text-muted-foreground"
            aria-label={t('stageVideoTransport.sourceTimeLabel')}
          >
            {t('stageVideoTransport.sourceTime', {
              current: formatVideoTimestamp(sourceTimeMs),
              start: formatVideoTimestamp(startMs),
              end: formatVideoTimestamp(effectiveEndMs),
            })}
          </span>
        </>
      ) : (
        <span className="text-muted-foreground">{t('stageVideoTransport.selectVideoHint')}</span>
      )}
    </div>
  );
}
