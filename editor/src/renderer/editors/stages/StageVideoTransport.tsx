import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { Pause, Play, SkipBack, SkipForward } from 'lucide-react';
import { useTranslation } from 'react-i18next';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { nextFocusedPreviewSampleSeq } from '@/preview/use-focused-preview-sample-time';
import { useVideoPreparation } from '@/video/useVideoPreparation';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../../shared/project-schema/authoring-spatial';

const DEFAULT_FRAME_STEP_MS = 33;

export function nextVideoPreviewSampleSeq(): number {
  return nextFocusedPreviewSampleSeq();
}

export function formatVideoTimestamp(ms: number): string {
  const clamped = Math.max(0, Math.round(ms));
  const totalSeconds = Math.floor(clamped / 1000);
  const minutes = Math.floor(totalSeconds / 60);
  const seconds = totalSeconds % 60;
  const millis = clamped % 1000;
  return `${minutes}:${String(seconds).padStart(2, '0')}.${String(millis).padStart(3, '0')}`;
}

export function formatCompactVideoTime(ms: number): string {
  const clamped = Math.max(0, Math.round(ms));
  if (clamped < 60_000) return `${(clamped / 1000).toFixed(1)}s`;
  const totalTenths = Math.round(clamped / 100);
  const minutes = Math.floor(totalTenths / 600);
  const seconds = Math.floor((totalTenths % 600) / 10);
  const tenths = totalTenths % 10;
  return `${minutes}:${String(seconds).padStart(2, '0')}.${tenths}`;
}

export function formatVideoFrameProgress(
  positionMs: number,
  clipDurationMs: number,
  frameStepMs = DEFAULT_FRAME_STEP_MS,
): string {
  const safeDuration = Math.max(0, Math.round(clipDurationMs));
  const clamped = clampClipTimeMs(positionMs, safeDuration);
  const totalFrames = Math.max(1, Math.round(safeDuration / Math.max(1, frameStepMs)));
  const currentFrame =
    safeDuration <= 0
      ? 1
      : clamped >= safeDuration
        ? totalFrames
        : Math.min(totalFrames, Math.floor(clamped / Math.max(1, frameStepMs)) + 1);
  return `${currentFrame}/${totalFrames} (${formatCompactVideoTime(clamped)} / ${formatCompactVideoTime(safeDuration)})`;
}

export interface SelectedStageVideoInfo {
  nodePath: string[];
  nodeId: string;
  assetId: string;
  startMs: number;
  endMs: number | null;
  sourceDurationMs: number | null;
  speed: number;
  loop: boolean;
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
      speed: node.visual.speed,
      loop: node.visual.loop,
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
      speed: node.visual.playback?.rate ?? 1,
      loop: (node.visual.playback?.repeat ?? 'loop') === 'loop',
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
  positionMs: controlledPositionMs,
  onPositionChange,
  onScrubStart,
  playAllStartedAtMs = null,
  playAllOffsetMs = 0,
  onError,
}: {
  project: AuthoringProject | null | undefined;
  projectSessionId: string | null | undefined;
  selectedNode: StageNodeData | undefined;
  selectedNodePath: readonly string[] | undefined;
  lease: PreviewHostLease | null;
  generation: number | undefined;
  positionMs?: number;
  onPositionChange?: (positionMs: number) => void;
  onScrubStart?: () => void;
  playAllStartedAtMs?: number | null;
  playAllOffsetMs?: number;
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

  const knownSourceDurationMs =
    preparation.status?.endpointMs ??
    selectedVideo?.sourceDurationMs ??
    selectedVideo?.endMs ??
    null;
  const hasKnownDuration = knownSourceDurationMs !== null;
  const sourceDurationMs = knownSourceDurationMs ?? 1000;
  const startMs = selectedVideo?.startMs ?? 0;
  const effectiveEndMs =
    selectedVideo?.endMs !== null && selectedVideo?.endMs !== undefined
      ? selectedVideo.endMs
      : Math.max(startMs, sourceDurationMs);
  const clipDurationMs = Math.max(0, effectiveEndMs - startMs);

  const [playing, setPlaying] = useState(false);
  const [uncontrolledPositionMs, setUncontrolledPositionMs] = useState(0);
  const [livePlayAllPositionMs, setLivePlayAllPositionMs] = useState(0);
  const playAllActive = playAllStartedAtMs !== null;
  const rawPositionMs = controlledPositionMs ?? uncontrolledPositionMs;
  const clampedPositionMs = hasKnownDuration
    ? clampClipTimeMs(rawPositionMs, clipDurationMs)
    : Math.max(0, Math.round(rawPositionMs));
  const displayedPositionMs = playAllActive
    ? clampClipTimeMs(livePlayAllPositionMs, clipDurationMs)
    : clampedPositionMs;
  const hasParkedPosition = rawPositionMs > 0;

  const positionRef = useRef(clampedPositionMs);
  positionRef.current = clampedPositionMs;
  const isControlledRef = useRef(controlledPositionMs !== undefined);
  isControlledRef.current = controlledPositionMs !== undefined;
  const onPositionChangeRef = useRef(onPositionChange);
  onPositionChangeRef.current = onPositionChange;
  const selectedNodePathRef = useRef(selectedVideo?.nodePath);
  selectedNodePathRef.current = selectedVideo?.nodePath;
  const latestError = useRef(onError);
  latestError.current = onError;
  const latestSendSeq = useRef(0);

  const setPosition = useCallback(
    (next: number) => {
      const clamped = clampClipTimeMs(next, clipDurationMs);
      positionRef.current = clamped;
      if (onPositionChangeRef.current) onPositionChangeRef.current(clamped);
      else setUncontrolledPositionMs(clamped);
    },
    [clipDurationMs],
  );

  const sendSample = useCallback(
    (timeMs: number) => {
      const nodePath = selectedNodePathRef.current;
      if (!lease || !generation || !nodePath?.length) return;
      const clamped = clampClipTimeMs(timeMs, clipDurationMs);
      const seq = nextVideoPreviewSampleSeq();
      latestSendSeq.current = seq;
      const targetPath = [...nodePath];
      void lease
        .send((controller) =>
          controller.setFocusedPreviewSampleTime(generation, seq, clamped, undefined, targetPath),
        )
        .catch((error: unknown) => {
          if (seq === latestSendSeq.current) {
            latestError.current(error instanceof Error ? error.message : String(error));
          }
        });
    },
    [clipDurationMs, generation, lease],
  );

  // Stop local playback when switching nodes while keeping parked timestamps intact.
  useEffect(() => {
    setPlaying(false);
    if (!isControlledRef.current) setUncontrolledPositionMs(0);
  }, [selectedKey]);

  // Clamp position inside updated trim boundaries once the clip duration is known.
  useEffect(() => {
    if (hasKnownDuration && rawPositionMs > clipDurationMs) {
      setPosition(clipDurationMs);
      if (hasParkedPosition) sendSample(clipDurationMs);
    }
  }, [clipDurationMs, hasKnownDuration, hasParkedPosition, rawPositionMs, sendSample, setPosition]);

  useEffect(() => {
    if (playAllActive) setPlaying(false);
  }, [playAllActive]);

  // Keep the scrubber synced with live Play All playback without sending redundant seeks.
  useEffect(() => {
    if (!playAllActive || !selectedVideo || clipDurationMs <= 0) {
      setLivePlayAllPositionMs(0);
      return;
    }
    let frame = 0;
    const rate =
      Number.isFinite(selectedVideo.speed) && selectedVideo.speed > 0 ? selectedVideo.speed : 1;
    const looping = selectedVideo.loop;
    const update = (now: number) => {
      const elapsed = playAllOffsetMs + Math.max(0, (now - playAllStartedAtMs) * rate);
      const next = looping
        ? Math.floor(elapsed) % clipDurationMs
        : Math.min(clipDurationMs, Math.round(elapsed));
      setLivePlayAllPositionMs(next);
      if (looping || elapsed < clipDurationMs) {
        frame = requestAnimationFrame(update);
      }
    };
    update(performance.now());
    return () => cancelAnimationFrame(frame);
  }, [playAllActive, playAllStartedAtMs, playAllOffsetMs, selectedVideo, clipDurationMs]);

  useEffect(() => {
    if (playAllActive || !playing || !selectedKey || !lease || !generation || clipDurationMs <= 0) {
      return;
    }
    let frame = 0;
    const started = performance.now();
    const offset = positionRef.current;
    const tick = (now: number) => {
      const elapsed = Math.max(0, Math.round(now - started + offset));
      const next = Math.min(clipDurationMs, elapsed);
      setPosition(next);
      sendSample(next);
      if (elapsed >= clipDurationMs) {
        setPlaying(false);
      } else {
        frame = requestAnimationFrame(tick);
      }
    };
    frame = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(frame);
  }, [
    playAllActive,
    playing,
    selectedKey,
    lease,
    generation,
    clipDurationMs,
    sendSample,
    setPosition,
  ]);

  if (!selectedVideo) return null;

  const disabled = !lease || !generation;
  const isPlayingAny = playing || playAllActive;
  const sourceTimeMs = startMs + displayedPositionMs;
  const isTrimmed = startMs > 0 || selectedVideo.endMs !== null;
  const tooltip = isTrimmed
    ? t('stageVideoTransport.sourceTime', {
        current: formatVideoTimestamp(sourceTimeMs),
        start: formatVideoTimestamp(startMs),
        end: formatVideoTimestamp(effectiveEndMs),
      })
    : undefined;

  return (
    <div
      className="space-y-1.5 rounded border border-border/60 bg-muted/20 p-1.5 text-xs"
      role="region"
      aria-label={t('stageVideoTransport.label')}
    >
      <div className="flex items-center gap-1">
        <button
          type="button"
          disabled={disabled || clipDurationMs <= 0}
          aria-label={isPlayingAny ? t('stageVideoTransport.pause') : t('stageVideoTransport.play')}
          title={isPlayingAny ? t('stageVideoTransport.pause') : t('stageVideoTransport.play')}
          className="inline-flex items-center justify-center rounded p-1 hover:bg-muted disabled:opacity-50"
          onClick={() => {
            if (playAllActive) {
              const parked = displayedPositionMs;
              onScrubStart?.();
              setPlaying(false);
              setPosition(parked);
              sendSample(parked);
              return;
            }
            onScrubStart?.();
            if (!playing && clampedPositionMs >= clipDurationMs) {
              setPosition(0);
              sendSample(0);
            }
            setPlaying((value) => !value);
          }}
        >
          {isPlayingAny ? <Pause className="size-3.5" /> : <Play className="size-3.5" />}
        </button>

        <button
          type="button"
          disabled={disabled || displayedPositionMs <= 0}
          aria-label={t('stageVideoTransport.stepBack')}
          title={t('stageVideoTransport.stepBack')}
          className="inline-flex items-center justify-center rounded p-1 hover:bg-muted disabled:opacity-50"
          onClick={() => {
            onScrubStart?.();
            setPlaying(false);
            const next = stepVideoFrameMs(displayedPositionMs, -1, clipDurationMs);
            setPosition(next);
            sendSample(next);
          }}
        >
          <SkipBack className="size-3" />
        </button>

        <button
          type="button"
          disabled={disabled || displayedPositionMs >= clipDurationMs}
          aria-label={t('stageVideoTransport.stepForward')}
          title={t('stageVideoTransport.stepForward')}
          className="inline-flex items-center justify-center rounded p-1 hover:bg-muted disabled:opacity-50"
          onClick={() => {
            onScrubStart?.();
            setPlaying(false);
            const next = stepVideoFrameMs(displayedPositionMs, 1, clipDurationMs);
            setPosition(next);
            sendSample(next);
          }}
        >
          <SkipForward className="size-3" />
        </button>

        <span
          className="ml-auto truncate text-[11px] tabular-nums text-muted-foreground"
          aria-label={t('stageVideoTransport.clipTimeLabel')}
          title={tooltip}
        >
          {formatVideoFrameProgress(displayedPositionMs, clipDurationMs)}
        </span>
      </div>

      <input
        aria-label={t('stageVideoTransport.scrub')}
        type="range"
        className="w-full"
        min={0}
        max={Math.max(1, clipDurationMs, displayedPositionMs)}
        step={1}
        value={displayedPositionMs}
        disabled={disabled || clipDurationMs <= 0}
        onChange={(event) => {
          const next = clampClipTimeMs(event.currentTarget.valueAsNumber, clipDurationMs);
          onScrubStart?.();
          setPlaying(false);
          setPosition(next);
          sendSample(next);
        }}
      />
    </div>
  );
}
