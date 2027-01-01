import { useEffect, useRef, useState, type PointerEvent } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  audioLoopPreviewOffset,
  estimateAudioPcmBytes,
  AUDIO_PCM_BUDGET_BYTES,
} from '../../../shared/audio-waveform';
import type { AudioLoopRange } from '../../../shared/project-schema/authoring-assets';
import { audioWaveformResources, calculateAudioPeaks } from './audio-waveform-resources';

type Status =
  | 'loading'
  | 'ready'
  | 'unknown'
  | 'budget'
  | 'busy'
  | 'unverified'
  | 'decodeFailed'
  | 'unavailable';
type Marker = 'startMs' | 'endMs';
interface LoadedWaveform {
  buffer: AudioBuffer;
  context: AudioContext;
  peaks: Float32Array;
}

interface AudioLoopEditorProps {
  sessionId: string | null;
  assetId: string;
  loop: AudioLoopRange | undefined;
  authoredDuration: number | undefined;
  onCommit: (loop: AudioLoopRange | undefined) => Promise<boolean>;
}

export function AudioLoopEditor({
  sessionId,
  assetId,
  loop,
  authoredDuration,
  onCommit,
}: AudioLoopEditorProps) {
  const { t } = useTranslation('workspace');
  const [status, setStatus] = useState<Status>('loading');
  const [url, setUrl] = useState<string | null>(null);
  const [mediaFailed, setMediaFailed] = useState(false);
  const [duration, setDuration] = useState<number | null>(null);
  const [peaks, setPeaks] = useState<Float32Array | null>(null);
  const [attempt, setAttempt] = useState(0);
  const [testing, setTesting] = useState(false);
  const [playhead, setPlayhead] = useState(0);
  const [startText, setStartText] = useState(String(loop?.startMs ?? 0));
  const [endText, setEndText] = useState(String(loop?.endMs ?? 0));
  const [invalid, setInvalid] = useState(false);
  const [drag, setDrag] = useState<AudioLoopRange | null>(null);
  const audio = useRef<HTMLAudioElement>(null);
  const canvas = useRef<HTMLCanvasElement>(null);
  const loaded = useRef<LoadedWaveform | null>(null);
  const audition = useRef<{
    node: AudioBufferSourceNode;
    startedAt: number;
    offset: number;
    loop: AudioLoopRange;
  } | null>(null);
  const auditionGeneration = useRef(0);
  const pointer = useRef<{ marker: Marker; range: AudioLoopRange } | null>(null);
  const maxMs = Math.floor(Math.min(duration ?? Infinity, authoredDuration ?? Infinity) * 1000);

  function stopAudition() {
    auditionGeneration.current++;
    const current = audition.current;
    audition.current = null;
    if (current) {
      try {
        current.node.stop();
      } catch {
        /* The source may not have started. */
      }
      current.node.disconnect();
    }
    setTesting(false);
  }

  useEffect(() => {
    setStartText(String(loop?.startMs ?? 0));
    setEndText(String(loop?.endMs ?? 0));
    setInvalid(false);
    stopAudition();
  }, [loop?.startMs, loop?.endMs]);

  useEffect(() => {
    let canceled = false;
    let context: AudioContext | null = null;
    let reservation: ReturnType<typeof audioWaveformResources.reserve> = null;
    setStatus('loading');
    setUrl(null);
    setMediaFailed(false);
    setDuration(null);
    setPeaks(null);
    setPlayhead(0);
    if (!sessionId) {
      setStatus('unavailable');
      return;
    }
    const load = async () => {
      try {
        const inspected = await window.noveltea.inspectProjectAudioWaveform(sessionId, assetId);
        if (canceled) return;
        if (!inspected.ok) {
          setStatus('unavailable');
          return;
        }
        setUrl(inspected.url);
        setDuration(inspected.durationSeconds);
        if (inspected.durationSeconds === null || inspected.channels === null) {
          setStatus('unknown');
          return;
        }
        context = new AudioContext();
        const estimate = estimateAudioPcmBytes(inspected, context.sampleRate);
        if (estimate === null || estimate > AUDIO_PCM_BUDGET_BYTES) {
          setStatus(estimate === null ? 'unknown' : 'budget');
          return;
        }
        reservation = audioWaveformResources.reserve(estimate);
        while (!reservation && audioWaveformResources.decoding) {
          await audioWaveformResources.whenIdle();
          if (canceled) return;
          reservation = audioWaveformResources.reserve(estimate);
        }
        if (!reservation) {
          setStatus('busy');
          return;
        }
        let bytes = await window.noveltea.readProjectAudioWaveformBytes(
          sessionId,
          assetId,
          inspected.contentHash,
          context.sampleRate,
        );
        if (canceled) return;
        if (!bytes) {
          setStatus('unverified');
          return;
        }
        const encoded = new ArrayBuffer(bytes.byteLength);
        new Uint8Array(encoded).set(bytes);
        bytes = null;
        const buffer = await context.decodeAudioData(encoded);
        if (canceled) return;
        if (buffer.length * buffer.numberOfChannels * 4 > estimate) {
          setStatus('decodeFailed');
          return;
        }
        const waveform =
          audioWaveformResources.getPeaks(inspected.contentHash) ?? calculateAudioPeaks(buffer);
        audioWaveformResources.cachePeaks(inspected.contentHash, waveform);
        loaded.current = { buffer, context, peaks: waveform };
        reservation.settle(true);
        setPeaks(waveform);
        setDuration(buffer.duration);
        setStatus('ready');
      } catch {
        if (!canceled) setStatus('decodeFailed');
      } finally {
        if (canceled || !loaded.current) {
          reservation?.settle(false);
          if (context && context.state !== 'closed') void context.close().catch(() => undefined);
        }
      }
    };
    void load();
    return () => {
      canceled = true;
      stopAudition();
      loaded.current = null;
      reservation?.release();
      if (context && context.state !== 'closed') void context.close().catch(() => undefined);
    };
  }, [sessionId, assetId, attempt]);

  useEffect(() => {
    if (!testing) return;
    let frame = 0;
    const update = () => {
      const current = audition.current;
      const waveform = loaded.current;
      if (!current || !waveform) return;
      const start = current.loop.startMs / 1000;
      const end = current.loop.endMs / 1000;
      const elapsed = current.offset + waveform.context.currentTime - current.startedAt;
      setPlayhead(elapsed < end ? elapsed : start + ((elapsed - end) % (end - start)));
      frame = requestAnimationFrame(update);
    };
    frame = requestAnimationFrame(update);
    return () => cancelAnimationFrame(frame);
  }, [testing]);

  const visibleLoop = drag ?? loop;
  useEffect(() => {
    const element = canvas.current;
    if (!element || !peaks || !duration) return;
    const draw = () => {
      const width = Math.max(1, Math.round(element.clientWidth * window.devicePixelRatio));
      const height = Math.max(1, Math.round(element.clientHeight * window.devicePixelRatio));
      if (element.width !== width) element.width = width;
      if (element.height !== height) element.height = height;
      const ctx = element.getContext('2d');
      if (!ctx) return;
      ctx.clearRect(0, 0, width, height);
      const mid = height / 2;
      if (visibleLoop) {
        const start = (visibleLoop.startMs / (duration * 1000)) * width;
        const end = (visibleLoop.endMs / (duration * 1000)) * width;
        ctx.fillStyle = 'rgba(59, 130, 246, 0.18)';
        ctx.fillRect(start, 0, end - start, height);
      }
      ctx.strokeStyle = '#7898bc';
      ctx.beginPath();
      for (let index = 0; index < peaks.length / 2; index++) {
        const x = ((index + 0.5) / (peaks.length / 2)) * width;
        ctx.moveTo(x, mid - peaks[index * 2 + 1]! * mid);
        ctx.lineTo(x, mid - peaks[index * 2]! * mid);
      }
      ctx.stroke();
      const line = (seconds: number, color: string, thickness: number) => {
        const x = (seconds / duration) * width;
        ctx.fillStyle = color;
        ctx.fillRect(x - thickness / 2, 0, thickness, height);
      };
      if (visibleLoop) {
        line(visibleLoop.startMs / 1000, '#60a5fa', 4 * window.devicePixelRatio);
        line(visibleLoop.endMs / 1000, '#60a5fa', 4 * window.devicePixelRatio);
      }
      line(playhead, '#f59e0b', 2 * window.devicePixelRatio);
    };
    draw();
    const resize = new ResizeObserver(draw);
    resize.observe(element);
    return () => resize.disconnect();
  }, [peaks, duration, visibleLoop, playhead]);

  async function commit(range: AudioLoopRange | undefined) {
    if (
      range &&
      (!Number.isSafeInteger(range.startMs) ||
        !Number.isSafeInteger(range.endMs) ||
        range.startMs < 0 ||
        range.startMs >= range.endMs ||
        range.endMs > maxMs)
    ) {
      setInvalid(true);
      return;
    }
    setInvalid(!(await onCommit(range)));
  }

  function commitText() {
    if (!loop || (startText === String(loop.startMs) && endText === String(loop.endMs))) return;
    if (!/^\d+$/.test(startText) || !/^\d+$/.test(endText)) {
      setInvalid(true);
      return;
    }
    void commit({ startMs: Number(startText), endMs: Number(endText) });
  }

  function pointerMs(event: PointerEvent<HTMLCanvasElement>) {
    const rect = event.currentTarget.getBoundingClientRect();
    return Math.round(
      Math.min(1, Math.max(0, (event.clientX - rect.left) / rect.width)) * (duration ?? 0) * 1000,
    );
  }

  function pointerDown(event: PointerEvent<HTMLCanvasElement>) {
    if (event.button !== 0 || !duration) return;
    const ms = pointerMs(event);
    const tolerance = (10 / event.currentTarget.clientWidth) * duration * 1000;
    if (loop) {
      const marker = Math.abs(loop.startMs - ms) <= Math.abs(loop.endMs - ms) ? 'startMs' : 'endMs';
      if (Math.abs(loop[marker] - ms) <= tolerance) {
        pointer.current = { marker, range: { ...loop } };
        setDrag({ ...loop });
        event.currentTarget.setPointerCapture(event.pointerId);
        return;
      }
    }
    stopAudition();
    if (audio.current && !mediaFailed) {
      audio.current.currentTime = ms / 1000;
      setPlayhead(ms / 1000);
      void audio.current.play().catch(() => undefined);
    }
  }

  function pointerMove(event: PointerEvent<HTMLCanvasElement>) {
    const active = pointer.current;
    if (!active) return;
    const ms = pointerMs(event);
    const next = { ...active.range };
    if (active.marker === 'startMs') next.startMs = Math.max(0, Math.min(ms, next.endMs - 1));
    else next.endMs = Math.max(next.startMs + 1, Math.min(ms, maxMs));
    active.range = next;
    setDrag(next);
  }

  function pointerUp(event: PointerEvent<HTMLCanvasElement>) {
    const active = pointer.current;
    if (!active) return;
    pointer.current = null;
    setDrag(null);
    if (event.currentTarget.hasPointerCapture(event.pointerId)) {
      event.currentTarget.releasePointerCapture(event.pointerId);
    }
    if (active.range.startMs !== loop?.startMs || active.range.endMs !== loop?.endMs) {
      void commit(active.range);
    }
  }

  async function testLoop() {
    if (testing) {
      stopAudition();
      return;
    }
    const waveform = loaded.current;
    if (!waveform || !loop || loop.endMs > waveform.buffer.duration * 1000) return;
    audio.current?.pause();
    stopAudition();
    const generation = auditionGeneration.current;
    try {
      await waveform.context.resume();
      if (loaded.current !== waveform || generation !== auditionGeneration.current) return;
      const node = waveform.context.createBufferSource();
      node.buffer = waveform.buffer;
      node.loop = true;
      node.loopStart = loop.startMs / 1000;
      node.loopEnd = loop.endMs / 1000;
      node.connect(waveform.context.destination);
      const offset = audioLoopPreviewOffset(loop.endMs);
      const startedAt = waveform.context.currentTime;
      audition.current = { node, startedAt, offset, loop };
      node.start(startedAt, offset);
      setTesting(true);
    } catch {
      stopAudition();
      setStatus('decodeFailed');
    }
  }

  return (
    <div className="w-full space-y-3 p-3" data-testid="audio-loop-editor">
      {status !== 'ready' && status !== 'unavailable' ? (
        <p className="text-xs text-muted-foreground">{t(`audioLoop.${status}`)}</p>
      ) : null}
      {status === 'unavailable' || mediaFailed ? (
        <p role="status" className="text-xs text-muted-foreground">
          {t('audioLoop.unavailable')}
        </p>
      ) : null}
      {url && !mediaFailed ? (
        <audio
          ref={audio}
          src={url}
          controls
          preload="metadata"
          className="w-full"
          onError={() => setMediaFailed(true)}
          onLoadedMetadata={(event) => {
            const actual = event.currentTarget.duration;
            if (Number.isFinite(actual) && !loaded.current) setDuration(actual);
          }}
          onTimeUpdate={(event) => {
            if (!audition.current) setPlayhead(event.currentTarget.currentTime);
          }}
          onPlay={stopAudition}
        />
      ) : null}
      {peaks ? (
        <canvas
          ref={canvas}
          aria-label={t('audioLoop.waveform')}
          className="h-24 w-full touch-none cursor-crosshair rounded bg-muted"
          onPointerDown={pointerDown}
          onPointerMove={pointerMove}
          onPointerUp={pointerUp}
          onPointerCancel={() => {
            pointer.current = null;
            setDrag(null);
          }}
          onLostPointerCapture={() => {
            pointer.current = null;
            setDrag(null);
          }}
        />
      ) : null}
      <div className="flex flex-wrap items-center justify-between gap-2">
        <h3 className="text-sm font-medium">{t('audioLoop.title')}</h3>
        <Button
          size="sm"
          variant="outline"
          onClick={() =>
            void commit(
              loop
                ? undefined
                : {
                    startMs: 0,
                    endMs: Number.isFinite(maxMs) ? Math.max(1, maxMs) : 1000,
                  },
            )
          }
        >
          {t(loop ? 'audioLoop.clear' : 'audioLoop.enable')}
        </Button>
      </div>
      {loop ? (
        <div className="grid grid-cols-2 gap-2">
          <label className="text-xs">
            {t('audioLoop.start')}
            <Input
              inputMode="numeric"
              value={drag ? String(drag.startMs) : startText}
              onChange={(event) => setStartText(event.currentTarget.value)}
              onBlur={commitText}
              onKeyDown={(event) => {
                if (event.key === 'Enter') event.currentTarget.blur();
              }}
            />
          </label>
          <label className="text-xs">
            {t('audioLoop.end')}
            <Input
              inputMode="numeric"
              value={drag ? String(drag.endMs) : endText}
              onChange={(event) => setEndText(event.currentTarget.value)}
              onBlur={commitText}
              onKeyDown={(event) => {
                if (event.key === 'Enter') event.currentTarget.blur();
              }}
            />
          </label>
        </div>
      ) : null}
      {invalid ? (
        <p role="alert" className="text-xs text-destructive">
          {t('audioLoop.invalid')}
        </p>
      ) : null}
      {status === 'busy' ? (
        <Button size="sm" variant="outline" onClick={() => setAttempt((value) => value + 1)}>
          {t('audioLoop.retry')}
        </Button>
      ) : null}
      {peaks && loop ? (
        <Button size="sm" onClick={() => void testLoop()} disabled={loop.endMs > maxMs}>
          {t(testing ? 'audioLoop.stop' : 'audioLoop.test')}
        </Button>
      ) : null}
    </div>
  );
}
