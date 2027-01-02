import {
  Download,
  Lock,
  Pause,
  Play,
  Plus,
  Repeat,
  RotateCcw,
  Scissors,
  Sparkles,
  Square,
  Trash2,
  Unlock,
  Upload,
  ZoomIn,
  ZoomOut,
} from 'lucide-react';
import {
  forwardRef,
  useEffect,
  useImperativeHandle,
  useMemo,
  useRef,
  useState,
  type PointerEvent,
  type ReactNode,
} from 'react';
import { useTranslation } from 'react-i18next';

import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Label } from '@/components/ui/label';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
import { Switch } from '@/components/ui/switch';
import { cn } from '@/lib/utils';
import { buildJsonPointer, getJsonAtPointer, hasJsonAtPointer } from '@/project/json-pointer';
import { jsonValuesEqual } from '@/project/json-value';
import { nativePathIsDirty } from '@/project/native-dirty-index';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { useOptionalPreviewHostPool } from '@/preview/preview-host-pool';
import { speechSaveUnitId } from '@/project/save-unit-registry';
import { AUDIO_PCM_BUDGET_BYTES, estimateAudioPcmBytes } from '../../../shared/audio-waveform';
import type { DialogueLineCue } from '../../../shared/project-schema/authoring-dialogues';
import type {
  RevealTimingMarker,
  RevealTimingTrack,
  SpeechRecording,
  SpeechSidecar,
  SpeechTrackKey,
} from '../../../shared/project-schema/authoring-speech';
import type { NativeSpeechText } from '../../../main/services/native-authoring-worker-contract';
import type { CuePosition } from '../../../shared/project-schema/displayed-text';
import type { FocusedDialogueSpeechScrub } from '../../../shared/preview-protocol';
import {
  audioWaveformResources,
  calculateAudioPeaks,
} from '@/editors/assets/audio-waveform-resources';
import {
  DEFAULT_SPEECH_SNAP_OPTIONS,
  detectOnsetsAndPeaks,
  evaluateSpeechScrub,
  exportSpeechSidecarJson,
  fitTimingMarkers,
  generateRevealTimingMarkers,
  importSpeechSidecarJson,
  isTrackStale,
  moveTimingMarker,
  addTimingMarker,
  deleteTimingMarker,
  toggleTimingMarkerLock,
  projectCueRanges,
  revealPositionAtTime,
  snapTimeMs,
  timeAtGrapheme,
  wordBoundaryGraphemes,
  type SpeechRevealMode,
  type SpeechScrubEvaluation,
  type SpeechSnapOptions,
} from './speech-waveform-model';

type AudioStatus =
  | 'loading'
  | 'ready'
  | 'unknown'
  | 'budget'
  | 'busy'
  | 'unverified'
  | 'decodeFailed'
  | 'unavailable';

type PointerDrag =
  | { kind: 'scrub' }
  | { kind: 'select'; anchorMs: number }
  | { kind: 'marker'; index: number }
  | { kind: 'cue-edge'; cueId: string; edge: 'start' | 'end' };

interface LoadedAudio {
  buffer: AudioBuffer;
  context: AudioContext;
  peaks: Float32Array;
}

export interface SpeechWaveformTabState {
  playheadMs: number;
  zoom: number;
  panRatio: number;
  selection: { startMs: number; endMs: number } | null;
  toolMode: 'scrub' | 'select';
  loopEnabled: boolean;
  revealMode: SpeechRevealMode;
  selectedMarkerIndex: number | null;
  snapOptions: Omit<SpeechSnapOptions, 'durationMs'>;
}

export interface SpeechWaveformEditorHandle {
  captureTabState(): SpeechWaveformTabState;
  restoreTabState(state: unknown): void;
}

export interface SpeechWaveformPosition {
  timeMs: number;
  viewStartMs: number;
  viewEndMs: number;
  rms: number;
  playing: boolean;
  recording: SpeechRecording | null;
  contentHash: string | null;
  seek: (timeMs: number) => void;
}

export interface SpeechWaveformEditorProps {
  sessionId: string | null;
  assetId: string;
  assetLabel?: string;
  sidecar: SpeechSidecar | undefined;
  trackKey: SpeechTrackKey;
  track: RevealTimingTrack | undefined;
  /** Line cues projected onto the waveform lane (Expression spans, point cues, Voice). */
  cues?: readonly DialogueLineCue[];
  /** Offset from the start of the recording where this Voice Cue begins. */
  cueStartMs?: number;
  /** Authored duration fallback (in seconds) when PCM decode is unavailable. */
  authoredDurationSeconds?: number;
  selectedCueId?: string | null;
  onSelectCue?: (cueId: string) => void;
  /** Synchronized cue boundary drag callback (updates Dialogue/Localization atomically). */
  onCuePositionChange?: (cueId: string, position: CuePosition) => void;
  /** Commits updated markers for the current track under `speech:<assetId>`. */
  onCommitTrack: (
    track: RevealTimingTrack,
    label: string,
    recording: SpeechRecording,
  ) => Promise<boolean> | boolean;
  /** Commits a full validated sidecar replacement from canonical JSON import. */
  onImportSidecar: (sidecar: SpeechSidecar) => Promise<boolean> | boolean;
  /** Optional stale-track discard handler. */
  onDiscardTrack?: () => Promise<boolean> | boolean;
  /** Deterministic scrub callback for focused preview hosts (no side effects). */
  onScrub?: (evaluation: SpeechScrubEvaluation, working: FocusedDialogueSpeechScrub) => void;
  ownerTabId?: string;
  renderVisemes?: (position: SpeechWaveformPosition) => ReactNode;
  headerExtra?: ReactNode;
  overlay?: ReactNode;
  footer?: ReactNode;
  className?: string;
}

// A centered 20 ms PCM window gives the same loudness on every visit to a sample.
function sampleRecordingRms(buffer: AudioBuffer | undefined, timeMs: number): number {
  if (!buffer) return 0.125;
  const center = Math.round((timeMs / 1000) * buffer.sampleRate);
  const radius = Math.round(buffer.sampleRate / 100);
  const start = Math.max(0, center - radius);
  const end = Math.min(buffer.length, center + radius);
  if (end <= start) return 0;
  let sum = 0;
  for (let channel = 0; channel < buffer.numberOfChannels; channel += 1) {
    const data = buffer.getChannelData(channel);
    for (let index = start; index < end; index += 1) sum += data[index]! ** 2;
  }
  return Math.min(1, Math.sqrt(sum / ((end - start) * buffer.numberOfChannels)));
}

const EMPTY_MARKERS: readonly RevealTimingMarker[] = [];
const EMPTY_UNITS: readonly string[] = [];
const NO_SPEECH_TEXT: { text: NativeSpeechText | null; error: string | null } = {
  text: null,
  error: null,
};

/** Reads one Voice Cue's text from the host again after every accepted Project edit. */
function useSpeechText(sessionId: string | null, assetId: string, key: SpeechTrackKey) {
  const revision = useCommandStore((state) => state.nativeWorkingRevision);
  const { dialogue, line, voiceCue, textLocale } = key;
  const [state, setState] = useState(NO_SPEECH_TEXT);
  useEffect(() => {
    let canceled = false;
    setState((previous) => (previous.text || previous.error ? NO_SPEECH_TEXT : previous));
    if (!sessionId || typeof window.noveltea?.nativeProjectSpeechText !== 'function') return;
    window.noveltea
      .nativeProjectSpeechText(sessionId, assetId, { dialogue, line, voiceCue, textLocale })
      .then(
        (reply) => {
          if (!canceled) setState({ text: reply.speechText, error: reply.error });
        },
        (error: unknown) => {
          if (!canceled)
            setState({ text: null, error: error instanceof Error ? error.message : String(error) });
        },
      );
    return () => {
      canceled = true;
    };
  }, [assetId, dialogue, line, revision, sessionId, textLocale, voiceCue]);
  return state;
}

function formatMs(ms: number): string {
  const clamped = Math.max(0, Math.round(ms));
  const seconds = Math.floor(clamped / 1000);
  const remainder = clamped % 1000;
  return `${seconds}.${String(remainder).padStart(3, '0')}s`;
}

export const SpeechWaveformEditor = forwardRef<
  SpeechWaveformEditorHandle,
  SpeechWaveformEditorProps
>(function SpeechWaveformEditor(
  {
    sessionId,
    assetId,
    assetLabel,
    sidecar,
    trackKey,
    track,
    cues = [],
    cueStartMs = 0,
    authoredDurationSeconds,
    selectedCueId = null,
    onSelectCue,
    onCuePositionChange,
    onCommitTrack,
    onImportSidecar,
    onDiscardTrack,
    onScrub,
    ownerTabId,
    renderVisemes,
    headerExtra,
    overlay,
    footer,
    className,
  },
  ref,
) {
  const { t } = useTranslation('workspace');
  const pool = useOptionalPreviewHostPool();
  const active = !ownerTabId || !pool || pool.activeTabId === ownerTabId;
  const nativeDirtyIndex = useProjectStore((state) => state.nativeDirtyIndex);
  const currentDocument = useProjectStore((state) => state.document);
  const savedDocument = useProjectStore((state) => state.savedDocument);

  const saveUnitId = speechSaveUnitId(assetId);
  const speechPointer = buildJsonPointer(['speech', assetId]);
  const isDirty = useMemo(() => {
    if (nativeDirtyIndex && nativePathIsDirty(nativeDirtyIndex, speechPointer)) return true;
    const currentExists =
      currentDocument !== null && hasJsonAtPointer(currentDocument, speechPointer);
    const savedExists = savedDocument !== null && hasJsonAtPointer(savedDocument, speechPointer);
    if (currentExists !== savedExists) return true;
    if (!currentExists) return false;
    return !jsonValuesEqual(
      getJsonAtPointer(currentDocument!, speechPointer),
      getJsonAtPointer(savedDocument!, speechPointer),
    );
  }, [currentDocument, nativeDirtyIndex, savedDocument, speechPointer]);

  const [audioStatus, setAudioStatus] = useState<AudioStatus>('loading');
  const [peaks, setPeaks] = useState<Float32Array | null>(null);
  const [decodedDurationMs, setDecodedDurationMs] = useState<number | null>(null);
  const [recordingIdentity, setRecordingIdentity] = useState<{
    fingerprint?: string;
    contentHash: string;
  } | null>(null);
  const [zoom, setZoom] = useState(1);
  const [panRatio, setPanRatio] = useState(0);
  const [selection, setSelection] = useState<{ startMs: number; endMs: number } | null>(null);
  const [toolMode, setToolMode] = useState<'scrub' | 'select'>('scrub');
  const [playing, setPlaying] = useState(false);
  const [loopEnabled, setLoopEnabled] = useState(false);
  const [playheadMs, setPlayheadMs] = useState(0);
  const [revealMode, setRevealMode] = useState<SpeechRevealMode>('ordinary');
  const [selectedMarkerIndex, setSelectedMarkerIndex] = useState<number | null>(null);
  const [snapOptions, setSnapOptions] = useState<SpeechSnapOptions>({
    ...DEFAULT_SPEECH_SNAP_OPTIONS,
    durationMs: 1000,
  });
  const [importError, setImportError] = useState<string | null>(null);
  const [dragMarkers, setDragMarkers] = useState<RevealTimingMarker[] | null>(null);
  const [dragCuePosition, setDragCuePosition] = useState<{
    cueId: string;
    position: CuePosition;
  } | null>(null);
  const [snapIndicator, setSnapIndicator] = useState<string | null>(null);

  const canvasRef = useRef<HTMLCanvasElement>(null);
  const laneRef = useRef<HTMLDivElement>(null);
  const fileInputRef = useRef<HTMLInputElement>(null);
  const loadedAudioRef = useRef<LoadedAudio | null>(null);
  const dragRef = useRef<PointerDrag | null>(null);
  const auditionRef = useRef<{
    node: AudioBufferSourceNode;
    startedAt: number;
    offsetMs: number;
    loopStartMs: number;
    loopEndMs: number;
    loop: boolean;
  } | null>(null);

  const knownDurationMs =
    decodedDurationMs ??
    sidecar?.recording.durationMs ??
    (authoredDurationSeconds && authoredDurationSeconds > 0
      ? Math.round(authoredDurationSeconds * 1000)
      : null);
  const durationMs = Math.max(1, Math.round(knownDurationMs ?? 1000));
  const visibleMarkers = dragMarkers ?? track?.markers ?? EMPTY_MARKERS;
  const { text: speechText, error: speechTextError } = useSpeechText(sessionId, assetId, trackKey);
  const units = speechText?.units ?? EMPTY_UNITS;
  const spanStart = speechText?.spanStart ?? 0;
  const stale = Boolean(track && sidecar && isTrackStale(track, sidecar, speechText));
  const totalGraphemes = units.length;

  const viewDurationMs = Math.max(50, durationMs / Math.max(1, zoom));
  const maxPanMs = Math.max(0, durationMs - viewDurationMs);
  const viewStartMs = Math.min(maxPanMs, Math.max(0, panRatio * maxPanMs));
  const viewEndMs = viewStartMs + viewDurationMs;

  const analysis = useMemo(() => detectOnsetsAndPeaks(peaks, durationMs), [peaks, durationMs]);
  const wordBoundaries = useMemo(() => wordBoundaryGraphemes(units), [units]);
  const wordTimes = useMemo(
    () =>
      visibleMarkers.length > 0
        ? wordBoundaries.map((g) => timeAtGrapheme(visibleMarkers, g, durationMs))
        : [],
    [durationMs, visibleMarkers, wordBoundaries],
  );
  const effectiveCues = useMemo(
    () =>
      dragCuePosition
        ? cues.map((cue) =>
            cue.id === dragCuePosition.cueId ? { ...cue, position: dragCuePosition.position } : cue,
          )
        : cues,
    [cues, dragCuePosition],
  );
  const movingVoiceBoundary =
    dragCuePosition?.cueId === trackKey.voiceCue &&
    (dragCuePosition.position.start !== spanStart ||
      (dragCuePosition.position.end ?? speechText?.lineLength) !== spanStart + totalGraphemes);
  const workingMarkers =
    track && speechText && !stale && !movingVoiceBoundary ? visibleMarkers : EMPTY_MARKERS;
  const lineGraphemes = speechText?.lineLength ?? 0;
  const workingScrub = useMemo<FocusedDialogueSpeechScrub>(
    () => ({
      voice: workingMarkers.length
        ? {
            start: spanStart,
            length: totalGraphemes,
            markers: workingMarkers.map(({ timeMs, grapheme }) => ({ timeMs, grapheme })),
          }
        : null,
      expressions: effectiveCues.flatMap((cue) =>
        cue.kind === 'speaker-expression'
          ? [
              {
                id: cue.id,
                ...cue.position,
                order: cue.position.order ?? 0,
                expressionId: cue.expressionId,
                weight: cue.weight ?? 1,
              },
            ]
          : [],
      ),
    }),
    [effectiveCues, spanStart, totalGraphemes, workingMarkers],
  );
  const projectedCues = useMemo(
    () => projectCueRanges(effectiveCues, visibleMarkers, spanStart, durationMs),
    [durationMs, effectiveCues, spanStart, visibleMarkers],
  );

  const scrubEvaluation = useMemo(
    () =>
      evaluateSpeechScrub({
        cues: effectiveCues,
        markers: workingMarkers,
        timeMs: Math.round(playheadMs),
        revealMode,
        totalGraphemes,
        spanStart,
        lineGraphemes,
      }),
    [
      effectiveCues,
      lineGraphemes,
      playheadMs,
      revealMode,
      spanStart,
      totalGraphemes,
      workingMarkers,
    ],
  );

  useEffect(() => {
    if (active) onScrub?.(scrubEvaluation, workingScrub);
  }, [active, onScrub, scrubEvaluation, workingScrub]);

  function stopAudition() {
    const active = auditionRef.current;
    auditionRef.current = null;
    if (active) {
      try {
        active.node.stop();
      } catch {
        /* Source may already be stopped. */
      }
      active.node.disconnect();
    }
    setPlaying(false);
  }

  useEffect(() => {
    if (knownDurationMs === null) return;
    const maxMs = Math.max(1, Math.round(knownDurationMs));
    setPlayheadMs((prev) => Math.max(0, Math.min(maxMs, prev)));
    setSelection((prev) => {
      if (!prev) return null;
      const startMs = Math.max(0, Math.min(maxMs, prev.startMs));
      const endMs = Math.max(startMs, Math.min(maxMs, prev.endMs));
      return endMs > startMs ? { startMs, endMs } : null;
    });
  }, [knownDurationMs]);

  useEffect(() => {
    if (selectedMarkerIndex !== null && selectedMarkerIndex >= visibleMarkers.length) {
      setSelectedMarkerIndex(null);
    }
  }, [selectedMarkerIndex, visibleMarkers.length]);

  useImperativeHandle(
    ref,
    () => ({
      captureTabState: () => ({
        playheadMs: Math.round(playheadMs),
        zoom,
        panRatio,
        selection: selection
          ? { startMs: Math.round(selection.startMs), endMs: Math.round(selection.endMs) }
          : null,
        toolMode,
        loopEnabled,
        revealMode,
        selectedMarkerIndex,
        snapOptions: {
          enabled: snapOptions.enabled,
          thresholdMs: snapOptions.thresholdMs,
          onsets: snapOptions.onsets,
          peaks: snapOptions.peaks,
          words: snapOptions.words,
          playhead: snapOptions.playhead,
          cuesAndMarkers: snapOptions.cuesAndMarkers,
        },
      }),
      restoreTabState: (value) => {
        if (!value || typeof value !== 'object' || Array.isArray(value)) return;
        const candidate = value as Record<string, unknown>;
        stopAudition();
        const maxMs =
          knownDurationMs !== null ? Math.max(1, Math.round(knownDurationMs)) : 86_400_000;
        if (typeof candidate.playheadMs === 'number' && Number.isFinite(candidate.playheadMs)) {
          setPlayheadMs(Math.round(Math.max(0, Math.min(maxMs, candidate.playheadMs))));
        } else {
          setPlayheadMs(0);
        }
        if (typeof candidate.zoom === 'number' && Number.isFinite(candidate.zoom)) {
          setZoom(Math.max(1, Math.min(32, candidate.zoom)));
        } else {
          setZoom(1);
        }
        if (typeof candidate.panRatio === 'number' && Number.isFinite(candidate.panRatio)) {
          setPanRatio(Math.max(0, Math.min(1, candidate.panRatio)));
        } else {
          setPanRatio(0);
        }
        if (
          candidate.selection &&
          typeof candidate.selection === 'object' &&
          !Array.isArray(candidate.selection)
        ) {
          const sel = candidate.selection as Record<string, unknown>;
          if (
            typeof sel.startMs === 'number' &&
            Number.isFinite(sel.startMs) &&
            typeof sel.endMs === 'number' &&
            Number.isFinite(sel.endMs)
          ) {
            const rawStart = Math.round(Math.max(0, Math.min(maxMs, sel.startMs)));
            const rawEnd = Math.round(Math.max(0, Math.min(maxMs, sel.endMs)));
            const startMs = Math.min(rawStart, rawEnd);
            const endMs = Math.max(rawStart, rawEnd);
            setSelection(endMs > startMs ? { startMs, endMs } : null);
          } else {
            setSelection(null);
          }
        } else {
          setSelection(null);
        }
        setToolMode(candidate.toolMode === 'select' ? 'select' : 'scrub');
        setLoopEnabled(candidate.loopEnabled === true);
        setRevealMode(
          candidate.revealMode === 'instant' || candidate.revealMode === 'click-ahead'
            ? candidate.revealMode
            : 'ordinary',
        );
        if (
          typeof candidate.selectedMarkerIndex === 'number' &&
          Number.isInteger(candidate.selectedMarkerIndex) &&
          candidate.selectedMarkerIndex >= 0 &&
          candidate.selectedMarkerIndex < 65_536
        ) {
          setSelectedMarkerIndex(candidate.selectedMarkerIndex);
        } else {
          setSelectedMarkerIndex(null);
        }
        if (
          candidate.snapOptions &&
          typeof candidate.snapOptions === 'object' &&
          !Array.isArray(candidate.snapOptions)
        ) {
          const snap = candidate.snapOptions as Record<string, unknown>;
          setSnapOptions({
            durationMs,
            enabled:
              typeof snap.enabled === 'boolean'
                ? snap.enabled
                : DEFAULT_SPEECH_SNAP_OPTIONS.enabled,
            thresholdMs:
              typeof snap.thresholdMs === 'number' && Number.isFinite(snap.thresholdMs)
                ? Math.max(0, Math.min(5000, snap.thresholdMs))
                : DEFAULT_SPEECH_SNAP_OPTIONS.thresholdMs,
            onsets:
              typeof snap.onsets === 'boolean' ? snap.onsets : DEFAULT_SPEECH_SNAP_OPTIONS.onsets,
            peaks: typeof snap.peaks === 'boolean' ? snap.peaks : DEFAULT_SPEECH_SNAP_OPTIONS.peaks,
            words: typeof snap.words === 'boolean' ? snap.words : DEFAULT_SPEECH_SNAP_OPTIONS.words,
            playhead:
              typeof snap.playhead === 'boolean'
                ? snap.playhead
                : DEFAULT_SPEECH_SNAP_OPTIONS.playhead,
            cuesAndMarkers:
              typeof snap.cuesAndMarkers === 'boolean'
                ? snap.cuesAndMarkers
                : DEFAULT_SPEECH_SNAP_OPTIONS.cuesAndMarkers,
          });
        } else {
          setSnapOptions({ ...DEFAULT_SPEECH_SNAP_OPTIONS, durationMs });
        }
      },
    }),
    [
      durationMs,
      knownDurationMs,
      loopEnabled,
      panRatio,
      playheadMs,
      revealMode,
      selectedMarkerIndex,
      selection,
      snapOptions,
      toolMode,
      zoom,
    ],
  );

  // Decode audio peaks using the shared PCM memory budget and LRU peak cache.
  useEffect(() => {
    if (!active) return;
    let canceled = false;
    let context: AudioContext | null = null;
    let reservation: ReturnType<typeof audioWaveformResources.reserve> = null;
    setAudioStatus('loading');
    setPeaks(null);
    setDecodedDurationMs(null);
    setRecordingIdentity(null);
    stopAudition();
    if (!sessionId || typeof window.noveltea?.inspectProjectAudioWaveform !== 'function') {
      setAudioStatus('unavailable');
      return;
    }
    const load = async () => {
      try {
        const inspected = await window.noveltea.inspectProjectAudioWaveform(sessionId, assetId);
        if (canceled) return;
        if (!inspected.ok) {
          setAudioStatus('unavailable');
          return;
        }
        setRecordingIdentity({
          contentHash: inspected.contentHash,
          fingerprint: inspected.recordingFingerprint,
        });
        if (inspected.durationSeconds && inspected.durationSeconds > 0) {
          setDecodedDurationMs(Math.round(inspected.durationSeconds * 1000));
        }
        if (inspected.durationSeconds === null || inspected.channels === null) {
          setAudioStatus('unknown');
          return;
        }
        if (typeof AudioContext === 'undefined') {
          setAudioStatus('unavailable');
          return;
        }
        context = new AudioContext();
        const estimate = estimateAudioPcmBytes(inspected, context.sampleRate);
        if (estimate === null || estimate > AUDIO_PCM_BUDGET_BYTES) {
          setAudioStatus(estimate === null ? 'unknown' : 'budget');
          return;
        }
        reservation = audioWaveformResources.reserve(estimate);
        while (!reservation && audioWaveformResources.decoding) {
          await audioWaveformResources.whenIdle();
          if (canceled) return;
          reservation = audioWaveformResources.reserve(estimate);
        }
        if (!reservation) {
          setAudioStatus('busy');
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
          setAudioStatus('unverified');
          return;
        }
        const encoded = new ArrayBuffer(bytes.byteLength);
        new Uint8Array(encoded).set(bytes);
        bytes = null;
        const buffer = await context.decodeAudioData(encoded);
        if (canceled) return;
        const waveform =
          audioWaveformResources.getPeaks(inspected.contentHash) ?? calculateAudioPeaks(buffer);
        audioWaveformResources.cachePeaks(inspected.contentHash, waveform);
        loadedAudioRef.current = { buffer, context, peaks: waveform };
        reservation.settle(true);
        setPeaks(waveform);
        setDecodedDurationMs(Math.round(buffer.duration * 1000));
        setAudioStatus('ready');
      } catch {
        if (!canceled) setAudioStatus('decodeFailed');
      } finally {
        if (canceled || !loadedAudioRef.current) {
          reservation?.settle(false);
          if (context && context.state !== 'closed') void context.close().catch(() => undefined);
        }
      }
    };
    void load();
    return () => {
      canceled = true;
      stopAudition();
      loadedAudioRef.current = null;
      reservation?.release();
      if (context && context.state !== 'closed') void context.close().catch(() => undefined);
    };
  }, [active, assetId, sessionId]);

  useEffect(() => {
    if (!playing) return;
    let raf = 0;
    const tick = () => {
      const active = auditionRef.current;
      const loaded = loadedAudioRef.current;
      if (!active || !loaded) return;
      const elapsedMs = active.offsetMs + (loaded.context.currentTime - active.startedAt) * 1000;
      const span = Math.max(1, active.loopEndMs - active.loopStartMs);
      if (active.loop && elapsedMs >= active.loopEndMs) {
        setPlayheadMs(active.loopStartMs + ((elapsedMs - active.loopEndMs) % span));
      } else if (!active.loop && elapsedMs >= active.loopEndMs) {
        setPlayheadMs(active.loopEndMs);
        stopAudition();
        return;
      } else {
        setPlayheadMs(Math.min(durationMs, elapsedMs));
      }
      raf = requestAnimationFrame(tick);
    };
    raf = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(raf);
  }, [durationMs, playing]);

  function startAudition() {
    const loaded = loadedAudioRef.current;
    if (!loaded) return;
    stopAudition();
    const loopStartMs = selection ? selection.startMs : 0;
    const loopEndMs = selection ? selection.endMs : durationMs;
    const offsetMs = playheadMs >= loopStartMs && playheadMs < loopEndMs ? playheadMs : loopStartMs;
    const node = loaded.context.createBufferSource();
    node.buffer = loaded.buffer;
    node.connect(loaded.context.destination);
    node.loop = loopEnabled;
    if (loopEnabled) {
      node.loopStart = loopStartMs / 1000;
      node.loopEnd = loopEndMs / 1000;
    }
    const playDuration = loopEnabled ? undefined : Math.max(0.01, (loopEndMs - offsetMs) / 1000);
    if (loaded.context.state === 'suspended') {
      void loaded.context.resume().catch(() => undefined);
    }
    node.start(0, offsetMs / 1000, playDuration);
    auditionRef.current = {
      node,
      startedAt: loaded.context.currentTime,
      offsetMs,
      loopStartMs,
      loopEndMs,
      loop: loopEnabled,
    };
    setPlaying(true);
  }

  function timeToPercent(ms: number): number {
    return ((ms - viewStartMs) / viewDurationMs) * 100;
  }

  function pointerToRawMs(clientX: number): number {
    const rect = laneRef.current?.getBoundingClientRect();
    if (!rect || rect.width <= 0) return playheadMs;
    const ratio = Math.max(0, Math.min(1, (clientX - rect.left) / rect.width));
    return viewStartMs + ratio * viewDurationMs;
  }

  function snapMs(rawMs: number): number {
    const result = snapTimeMs(
      rawMs,
      { ...snapOptions, durationMs },
      {
        onsets: analysis.onsetTimesMs,
        peaks: analysis.peakTimesMs,
        wordTimes,
        playheadMs,
        cueTimes: projectedCues.flatMap((c) =>
          c.endMs !== undefined ? [c.startMs, c.endMs] : [c.startMs],
        ),
        markerTimes: visibleMarkers.map((m) => m.timeMs),
      },
    );
    setSnapIndicator(result.target);
    return result.timeMs;
  }

  // Draw waveform peaks, onset ticks, and selection onto the canvas.
  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const draw = () => {
      const dpr = window.devicePixelRatio || 1;
      const width = Math.max(1, Math.round(canvas.clientWidth * dpr));
      const height = Math.max(1, Math.round(canvas.clientHeight * dpr));
      if (canvas.width !== width) canvas.width = width;
      if (canvas.height !== height) canvas.height = height;
      const ctx = canvas.getContext('2d');
      if (!ctx) return;
      ctx.clearRect(0, 0, width, height);
      const mid = height / 2;

      if (selection) {
        const sx = ((selection.startMs - viewStartMs) / viewDurationMs) * width;
        const ex = ((selection.endMs - viewStartMs) / viewDurationMs) * width;
        ctx.fillStyle = 'rgba(59, 130, 246, 0.16)';
        ctx.fillRect(sx, 0, Math.max(1, ex - sx), height);
      }

      if (peaks && peaks.length >= 2) {
        const buckets = Math.floor(peaks.length / 2);
        ctx.strokeStyle = '#6b8eb8';
        ctx.lineWidth = Math.max(1, dpr);
        ctx.beginPath();
        for (let i = 0; i < buckets; i++) {
          const bucketMs = ((i + 0.5) / buckets) * durationMs;
          if (bucketMs < viewStartMs || bucketMs > viewEndMs) continue;
          const x = ((bucketMs - viewStartMs) / viewDurationMs) * width;
          ctx.moveTo(x, mid - peaks[i * 2 + 1]! * mid * 0.92);
          ctx.lineTo(x, mid - peaks[i * 2]! * mid * 0.92);
        }
        ctx.stroke();
      } else {
        ctx.strokeStyle = 'rgba(148, 163, 184, 0.35)';
        ctx.beginPath();
        ctx.moveTo(0, mid);
        ctx.lineTo(width, mid);
        ctx.stroke();
      }

      // Onset guide ticks along bottom edge.
      if (snapOptions.onsets && analysis.onsetTimesMs.length > 0) {
        ctx.strokeStyle = 'rgba(16, 185, 129, 0.45)';
        ctx.beginPath();
        for (const onsetMs of analysis.onsetTimesMs) {
          if (onsetMs < viewStartMs || onsetMs > viewEndMs) continue;
          const x = ((onsetMs - viewStartMs) / viewDurationMs) * width;
          ctx.moveTo(x, height - 8 * dpr);
          ctx.lineTo(x, height);
        }
        ctx.stroke();
      }
    };
    draw();
    if (typeof ResizeObserver === 'undefined') return;
    const observer = new ResizeObserver(draw);
    observer.observe(canvas);
    return () => observer.disconnect();
  }, [
    analysis.onsetTimesMs,
    durationMs,
    peaks,
    selection,
    snapOptions.onsets,
    viewDurationMs,
    viewEndMs,
    viewStartMs,
  ]);

  // New, regenerated and accepted tracks are made for the current text. Moving a marker is not an
  // acceptance, so a stale track stays stale until the author says otherwise.
  async function commitMarkers(
    markers: readonly RevealTimingMarker[],
    label: string,
    accept = !track,
  ) {
    if (accept && !speechText) return;
    const recording =
      sidecar && (!accept || sidecar.recording.fingerprint === speechText!.recordingFingerprint)
        ? sidecar.recording
        : { fingerprint: speechText!.recordingFingerprint, durationMs };
    const next: RevealTimingTrack =
      accept || !track
        ? {
            ...trackKey,
            displayFingerprint: speechText!.displayFingerprint,
            spokenFingerprint: speechText!.spokenFingerprint,
            markers: fitTimingMarkers(markers, totalGraphemes),
          }
        : { ...track, markers: [...markers] };
    await onCommitTrack(next, label, recording);
  }

  function handleGenerateDraft() {
    void commitMarkers(
      generateRevealTimingMarkers({
        graphemeCount: totalGraphemes,
        durationMs,
        cueStartMs,
        peaks,
        // Locked positions only have a meaning in the text and recording they were corrected for.
        lockedMarkers: stale ? [] : visibleMarkers.filter((marker) => marker.locked === true),
      }),
      t('speechWaveform.commands.generate'),
      true,
    );
  }

  function handleAddMarkerAtPlayhead() {
    const base =
      visibleMarkers.length >= 2
        ? visibleMarkers
        : [
            { timeMs: 0, grapheme: 0 },
            { timeMs: durationMs, grapheme: Math.max(1, totalGraphemes) },
          ];
    const grapheme = Math.round(revealPositionAtTime(base, playheadMs));
    const next = addTimingMarker(base, playheadMs, grapheme, durationMs);
    if (next) void commitMarkers(next, t('speechWaveform.commands.addMarker'));
  }

  function handleToggleLockSelected() {
    if (selectedMarkerIndex === null || !visibleMarkers[selectedMarkerIndex]) return;
    const next = toggleTimingMarkerLock(visibleMarkers, selectedMarkerIndex);
    void commitMarkers(next, t('speechWaveform.commands.toggleLock'));
  }

  function handleDeleteSelected() {
    if (selectedMarkerIndex === null) return;
    const next = deleteTimingMarker(visibleMarkers, selectedMarkerIndex);
    if (!next) return;
    setSelectedMarkerIndex(null);
    void commitMarkers(next, t('speechWaveform.commands.deleteMarker'));
  }

  function handleExportJson() {
    if (!sidecar && !speechText) return;
    const exportPayload: SpeechSidecar = sidecar ?? {
      recording: { fingerprint: speechText!.recordingFingerprint, durationMs },
      revealTimingTracks: [],
    };
    const json = exportSpeechSidecarJson(exportPayload);
    const blob = new Blob([json], { type: 'application/json' });
    const url = URL.createObjectURL(blob);
    const anchor = document.createElement('a');
    anchor.href = url;
    anchor.download = `${assetId}.speech.json`;
    anchor.click();
    URL.revokeObjectURL(url);
  }

  async function handleImportFile(file: File | undefined) {
    if (!file) return;
    setImportError(null);
    const text = await file.text();
    const result = importSpeechSidecarJson(text);
    if (!result.ok) {
      setImportError(result.error);
      return;
    }
    await onImportSidecar(result.sidecar);
  }

  function handleLanePointerDown(event: PointerEvent<HTMLDivElement>) {
    if (event.button !== 0) return;
    event.currentTarget.focus();
    const rawMs = pointerToRawMs(event.clientX);
    if (toolMode === 'select' || event.shiftKey) {
      const snapped = snapMs(rawMs);
      dragRef.current = { kind: 'select', anchorMs: snapped };
      setSelection({ startMs: snapped, endMs: snapped });
    } else {
      const snapped = snapMs(rawMs);
      dragRef.current = { kind: 'scrub' };
      setPlayheadMs(snapped);
    }
    event.currentTarget.setPointerCapture?.(event.pointerId);
  }

  function handleLanePointerMove(event: PointerEvent<HTMLDivElement>) {
    const drag = dragRef.current;
    if (!drag) return;
    const snapped = snapMs(pointerToRawMs(event.clientX));
    if (drag.kind === 'scrub') {
      setPlayheadMs(snapped);
    } else if (drag.kind === 'select') {
      setSelection({
        startMs: Math.min(drag.anchorMs, snapped),
        endMs: Math.max(drag.anchorMs, snapped),
      });
    } else if (drag.kind === 'marker') {
      const base = dragMarkers ?? track?.markers ?? [];
      const target = base[drag.index];
      if (!target || target.locked) return;
      const moved = moveTimingMarker(base, drag.index, snapped, target.grapheme, durationMs);
      if (moved) setDragMarkers(moved);
    } else if (drag.kind === 'cue-edge') {
      const cue = cues.find((c) => c.id === drag.cueId);
      if (!cue) return;
      const nextGrapheme =
        spanStart +
        Math.min(totalGraphemes, Math.round(revealPositionAtTime(visibleMarkers, snapped)));
      const position: CuePosition =
        drag.edge === 'start'
          ? {
              ...cue.position,
              start:
                cue.position.end !== undefined
                  ? Math.min(nextGrapheme, Math.max(0, cue.position.end - 1))
                  : nextGrapheme,
            }
          : {
              ...cue.position,
              end: Math.max(cue.position.start + 1, nextGrapheme),
            };
      setDragCuePosition({ cueId: cue.id, position });
    }
  }

  function handleLanePointerUp() {
    const drag = dragRef.current;
    dragRef.current = null;
    setSnapIndicator(null);
    if (!drag) return;
    if (drag.kind === 'marker' && dragMarkers) {
      const finalMarkers = dragMarkers;
      setDragMarkers(null);
      void commitMarkers(finalMarkers, t('speechWaveform.commands.moveMarker'));
    } else if (drag.kind === 'cue-edge' && dragCuePosition) {
      const finalCue = dragCuePosition;
      setDragCuePosition(null);
      onCuePositionChange?.(finalCue.cueId, finalCue.position);
    } else if (drag.kind === 'select' && selection && selection.endMs - selection.startMs < 10) {
      setSelection(null);
    }
  }

  const revealedInSpan = Math.max(
    0,
    Math.min(totalGraphemes, scrubEvaluation.revealedGrapheme - spanStart),
  );
  const revealedText = units.slice(0, revealedInSpan).join('');
  const unrevealedText = units.slice(revealedInSpan).join('');
  const revealModeItems = useMemo(
    () => [
      { value: 'ordinary', label: t('speechWaveform.revealModes.ordinary') },
      { value: 'instant', label: t('speechWaveform.revealModes.instant') },
      { value: 'click-ahead', label: t('speechWaveform.revealModes.clickAhead') },
    ],
    [t],
  );

  return (
    <section
      className={cn('space-y-3 rounded border bg-background p-3', className)}
      data-save-unit={saveUnitId}
      data-testid="speech-waveform-editor"
      tabIndex={-1}
    >
      <div className="flex flex-wrap items-center justify-between gap-2">
        <div className="flex flex-wrap items-center gap-2">
          <h4 className="text-xs font-semibold uppercase tracking-wide text-muted-foreground">
            {t('speechWaveform.title')}
          </h4>
          <Badge variant="outline" className="font-mono text-[10px]">
            {assetLabel ?? assetId}
          </Badge>
          <Badge variant="secondary" className="font-mono text-[10px]">
            {trackKey.textLocale}
          </Badge>
          {isDirty && (
            <Badge variant="default" data-testid="speech-waveform-dirty" className="text-[10px]">
              {t('speechWaveform.dirty')}
            </Badge>
          )}
          {stale && (
            <Badge
              variant="destructive"
              data-testid="speech-waveform-stale"
              className="text-[10px]"
            >
              {t('speechWaveform.stale.badge')}
            </Badge>
          )}
          <span className="font-mono text-[11px] text-muted-foreground">
            {formatMs(playheadMs)} / {formatMs(durationMs)}
          </span>
        </div>
        <div className="flex flex-wrap items-center gap-1">
          {headerExtra}
          <Button
            type="button"
            size="sm"
            variant="outline"
            disabled={!speechText}
            onClick={handleGenerateDraft}
            data-testid="speech-waveform-generate"
          >
            <Sparkles className="mr-1 h-3.5 w-3.5" />
            {track
              ? t('speechWaveform.actions.regenerateUnlocked')
              : t('speechWaveform.actions.generateDraft')}
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={handleExportJson}
            data-testid="speech-waveform-export"
          >
            <Download className="mr-1 h-3.5 w-3.5" />
            {t('speechWaveform.actions.export')}
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={() => fileInputRef.current?.click()}
            data-testid="speech-waveform-import"
          >
            <Upload className="mr-1 h-3.5 w-3.5" />
            {t('speechWaveform.actions.import')}
          </Button>
          <input
            ref={fileInputRef}
            type="file"
            accept=".json,application/json"
            className="sr-only"
            onChange={(event) => {
              void handleImportFile(event.currentTarget.files?.[0]);
              event.currentTarget.value = '';
            }}
          />
        </div>
      </div>

      {stale && (
        <div
          className="flex flex-wrap items-center justify-between gap-2 rounded border border-destructive/40 bg-destructive/5 p-2 text-xs"
          data-testid="speech-waveform-stale-banner"
        >
          <span>{t('speechWaveform.stale.description')}</span>
          <div className="flex flex-wrap gap-1">
            <Button
              type="button"
              size="sm"
              variant="outline"
              disabled={!speechText}
              onClick={handleGenerateDraft}
            >
              <RotateCcw className="mr-1 h-3 w-3" />
              {t('speechWaveform.stale.regenerate')}
            </Button>
            <Button
              type="button"
              size="sm"
              variant="outline"
              disabled={!speechText}
              onClick={() =>
                void commitMarkers(
                  visibleMarkers,
                  t('speechWaveform.commands.adjustManually'),
                  true,
                )
              }
            >
              {t('speechWaveform.stale.adjustManually')}
            </Button>
            <Button
              type="button"
              size="sm"
              variant="outline"
              onClick={() => fileInputRef.current?.click()}
            >
              {t('speechWaveform.stale.importReplacement')}
            </Button>
            {onDiscardTrack && (
              <Button
                type="button"
                size="sm"
                variant="destructive"
                onClick={() => void onDiscardTrack()}
              >
                {t('speechWaveform.stale.discard')}
              </Button>
            )}
          </div>
        </div>
      )}

      {speechTextError && (
        <p className="text-xs text-muted-foreground" data-testid="speech-text-unavailable">
          {t('speechWaveform.errors.textUnavailable', { message: speechTextError })}
        </p>
      )}

      {importError && (
        <div
          className="rounded border border-destructive/50 bg-destructive/10 px-2 py-1 text-xs text-destructive"
          role="alert"
        >
          {t('speechWaveform.errors.importFailed', { message: importError })}
        </div>
      )}

      {/* Transport, Zoom, Selection & Reveal mode toolbar */}
      <div className="flex flex-wrap items-center justify-between gap-2 border-y py-1.5 text-xs">
        <div className="flex flex-wrap items-center gap-1">
          <Button
            type="button"
            size="sm"
            variant="outline"
            disabled={audioStatus !== 'ready'}
            onClick={() => (playing ? stopAudition() : startAudition())}
            aria-label={
              playing ? t('speechWaveform.transport.pause') : t('speechWaveform.transport.play')
            }
          >
            {playing ? <Pause className="h-3.5 w-3.5" /> : <Play className="h-3.5 w-3.5" />}
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={() => {
              stopAudition();
              setPlayheadMs(selection ? selection.startMs : 0);
            }}
            aria-label={t('speechWaveform.transport.stop')}
          >
            <Square className="h-3.5 w-3.5" />
          </Button>
          <Button
            type="button"
            size="sm"
            variant={loopEnabled ? 'default' : 'outline'}
            onClick={() => setLoopEnabled((value) => !value)}
            aria-label={t('speechWaveform.transport.loop')}
          >
            <Repeat className="h-3.5 w-3.5" />
          </Button>
          <Button
            type="button"
            size="sm"
            variant={toolMode === 'select' ? 'default' : 'outline'}
            onClick={() => setToolMode((mode) => (mode === 'select' ? 'scrub' : 'select'))}
            aria-label={t('speechWaveform.tools.selectRange')}
          >
            <Scissors className="h-3.5 w-3.5" />
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={() => setZoom((z) => Math.max(1, Number((z / 1.5).toFixed(2))))}
            aria-label={t('speechWaveform.tools.zoomOut')}
          >
            <ZoomOut className="h-3.5 w-3.5" />
          </Button>
          <span className="min-w-10 text-center font-mono text-[11px]">{zoom.toFixed(1)}x</span>
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={() => setZoom((z) => Math.min(32, Number((z * 1.5).toFixed(2))))}
            aria-label={t('speechWaveform.tools.zoomIn')}
          >
            <ZoomIn className="h-3.5 w-3.5" />
          </Button>
          {selection && (
            <Badge variant="secondary" className="font-mono text-[10px]">
              {formatMs(selection.startMs)}–{formatMs(selection.endMs)}
            </Badge>
          )}
        </div>
        <div className="flex flex-wrap items-center gap-1">
          <Button type="button" size="sm" variant="outline" onClick={handleAddMarkerAtPlayhead}>
            <Plus className="mr-1 h-3 w-3" />
            {t('speechWaveform.markers.add')}
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            disabled={selectedMarkerIndex === null}
            onClick={handleToggleLockSelected}
          >
            {selectedMarkerIndex !== null && visibleMarkers[selectedMarkerIndex]?.locked ? (
              <Unlock className="mr-1 h-3 w-3" />
            ) : (
              <Lock className="mr-1 h-3 w-3" />
            )}
            {selectedMarkerIndex !== null && visibleMarkers[selectedMarkerIndex]?.locked
              ? t('speechWaveform.markers.unlock')
              : t('speechWaveform.markers.lock')}
          </Button>
          <Button
            type="button"
            size="sm"
            variant="outline"
            disabled={
              selectedMarkerIndex === null ||
              visibleMarkers.length <= 2 ||
              Boolean(visibleMarkers[selectedMarkerIndex]?.locked)
            }
            onClick={handleDeleteSelected}
          >
            <Trash2 className="mr-1 h-3 w-3" />
            {t('speechWaveform.markers.delete')}
          </Button>
          <Select
            items={revealModeItems}
            value={revealMode}
            onValueChange={(value) => setRevealMode(value as SpeechRevealMode)}
          >
            <SelectTrigger aria-label={t('speechWaveform.revealMode')}>
              <SelectValue />
            </SelectTrigger>
            <SelectContent>
              {revealModeItems.map((item) => (
                <SelectItem key={item.value} value={item.value}>
                  {item.label}
                </SelectItem>
              ))}
            </SelectContent>
          </Select>
        </div>
      </div>

      {/* Snapping toggles */}
      <div className="flex flex-wrap items-center gap-3 text-[11px] text-muted-foreground">
        <Label className="flex items-center gap-1.5 text-[11px]">
          <Switch
            checked={snapOptions.enabled}
            onCheckedChange={(enabled) => setSnapOptions((prev) => ({ ...prev, enabled }))}
          />
          {t('speechWaveform.snap.label')}
        </Label>
        {(
          [
            ['onsets', 'speechWaveform.snap.onsets'],
            ['peaks', 'speechWaveform.snap.peaks'],
            ['words', 'speechWaveform.snap.words'],
            ['playhead', 'speechWaveform.snap.playhead'],
            ['cuesAndMarkers', 'speechWaveform.snap.cuesAndMarkers'],
          ] as const
        ).map(([key, labelKey]) => (
          <label key={key} className="flex cursor-pointer items-center gap-1">
            <input
              type="checkbox"
              checked={snapOptions[key]}
              disabled={!snapOptions.enabled}
              onChange={(event) =>
                setSnapOptions((prev) => ({ ...prev, [key]: event.currentTarget.checked }))
              }
            />
            {t(labelKey)}
          </label>
        ))}
        {snapIndicator && (
          <Badge variant="outline" className="text-[10px]">
            {t('speechWaveform.snap.active', { target: snapIndicator })}
          </Badge>
        )}
      </div>

      {/* Interactive waveform + markers + cue span lane */}
      <div
        ref={laneRef}
        className="relative select-none overflow-hidden rounded border bg-muted/20 outline-none focus-visible:ring-2 focus-visible:ring-ring"
        tabIndex={0}
        role="slider"
        aria-label={t('speechWaveform.aria.scrub')}
        aria-valuemin={0}
        aria-valuemax={durationMs}
        aria-valuenow={Math.round(playheadMs)}
        onPointerDown={handleLanePointerDown}
        onPointerMove={handleLanePointerMove}
        onPointerUp={handleLanePointerUp}
        onPointerCancel={handleLanePointerUp}
        onDoubleClick={(event) => {
          const snapped = snapMs(pointerToRawMs(event.clientX));
          setPlayheadMs(snapped);
          const base =
            visibleMarkers.length >= 2
              ? visibleMarkers
              : [
                  { timeMs: 0, grapheme: 0 },
                  { timeMs: durationMs, grapheme: Math.max(1, totalGraphemes) },
                ];
          const next = addTimingMarker(
            base,
            snapped,
            Math.round(revealPositionAtTime(base, snapped)),
            durationMs,
          );
          if (next) void commitMarkers(next, t('speechWaveform.commands.addMarker'));
        }}
        onWheel={(event) => {
          if (!event.ctrlKey && !event.metaKey) return;
          event.preventDefault();
          const factor = event.deltaY < 0 ? 1.25 : 0.8;
          setZoom((z) => Math.max(1, Math.min(32, Number((z * factor).toFixed(2)))));
        }}
      >
        <div className="relative h-24 w-full">
          <canvas ref={canvasRef} className="h-full w-full" />
          {/* Timing markers */}
          {visibleMarkers.map((marker, index) => {
            const left = timeToPercent(marker.timeMs);
            if (left < -2 || left > 102) return null;
            return (
              <button
                key={`${index}-${marker.grapheme}`}
                type="button"
                data-testid={`speech-marker-${index}`}
                className={cn(
                  'absolute top-0 bottom-0 z-10 w-1.5 -translate-x-1/2 cursor-ew-resize',
                  marker.locked
                    ? 'bg-amber-500/80'
                    : selectedMarkerIndex === index
                      ? 'bg-sky-500'
                      : 'bg-sky-500/50 hover:bg-sky-500',
                )}
                style={{ left: `${left}%` }}
                title={`${marker.timeMs}ms → #${marker.grapheme}${marker.locked ? ' (locked)' : ''}`}
                onPointerDown={(event) => {
                  event.stopPropagation();
                  setSelectedMarkerIndex(index);
                  if (!marker.locked) {
                    dragRef.current = { kind: 'marker', index };
                    setDragMarkers([...visibleMarkers]);
                    laneRef.current?.setPointerCapture?.(event.pointerId);
                  }
                }}
              />
            );
          })}
          {/* Scrub playhead */}
          <div
            className="pointer-events-none absolute top-0 bottom-0 z-20 w-0.5 bg-rose-500"
            style={{ left: `${timeToPercent(playheadMs)}%` }}
          />
          {overlay}
        </div>

        {/* Expression spans & point cues lane */}
        <div className="relative min-h-8 border-t bg-background/80 px-1 py-1">
          {projectedCues.map((cue) => {
            const left = timeToPercent(cue.startMs);
            const isSelected = selectedCueId === cue.cueId;
            if (!cue.isSpan || cue.endMs === undefined) {
              return (
                <button
                  key={cue.cueId}
                  type="button"
                  data-testid={`speech-cue-point-${cue.cueId}`}
                  className={cn(
                    'absolute top-1.5 h-4 w-2 -translate-x-1/2 rounded-sm',
                    cue.kind === 'speaker-expression' ? 'bg-amber-500' : 'bg-blue-500',
                    isSelected && 'ring-2 ring-ring',
                  )}
                  style={{ left: `${left}%` }}
                  title={cue.label}
                  onPointerDown={(event) => {
                    event.stopPropagation();
                    onSelectCue?.(cue.cueId);
                  }}
                />
              );
            }
            const right = timeToPercent(cue.endMs);
            const width = Math.max(2, right - left);
            return (
              <div
                key={cue.cueId}
                data-testid={`speech-cue-span-${cue.cueId}`}
                className={cn(
                  'absolute top-1 flex h-5 items-center justify-between rounded px-1 text-[10px] font-medium text-white',
                  cue.kind === 'speaker-expression' ? 'bg-amber-600/85' : 'bg-blue-600/80',
                  isSelected && 'ring-2 ring-ring',
                )}
                style={{ left: `${left}%`, width: `${width}%` }}
                onPointerDown={(event) => {
                  event.stopPropagation();
                  onSelectCue?.(cue.cueId);
                }}
              >
                {onCuePositionChange && (
                  <button
                    type="button"
                    aria-label={t('speechWaveform.cues.dragStart', { id: cue.cueId })}
                    className="h-full w-1.5 cursor-ew-resize rounded-l bg-black/25 hover:bg-black/45"
                    onPointerDown={(event) => {
                      event.stopPropagation();
                      onSelectCue?.(cue.cueId);
                      dragRef.current = { kind: 'cue-edge', cueId: cue.cueId, edge: 'start' };
                      laneRef.current?.setPointerCapture?.(event.pointerId);
                    }}
                  />
                )}
                <span className="truncate px-0.5">{cue.label}</span>
                {onCuePositionChange && (
                  <button
                    type="button"
                    aria-label={t('speechWaveform.cues.dragEnd', { id: cue.cueId })}
                    className="h-full w-1.5 cursor-ew-resize rounded-r bg-black/25 hover:bg-black/45"
                    onPointerDown={(event) => {
                      event.stopPropagation();
                      onSelectCue?.(cue.cueId);
                      dragRef.current = { kind: 'cue-edge', cueId: cue.cueId, edge: 'end' };
                      laneRef.current?.setPointerCapture?.(event.pointerId);
                    }}
                  />
                )}
              </div>
            );
          })}
        </div>
      </div>

      {renderVisemes?.({
        timeMs: Math.round(playheadMs),
        viewStartMs,
        viewEndMs,
        rms: sampleRecordingRms(loadedAudioRef.current?.buffer, Math.round(playheadMs)),
        playing,
        recording:
          recordingIdentity?.fingerprint && decodedDurationMs
            ? { fingerprint: recordingIdentity.fingerprint, durationMs: decodedDurationMs }
            : null,
        contentHash: recordingIdentity?.contentHash ?? null,
        seek: (timeMs) => {
          stopAudition();
          setPlayheadMs(Math.round(Math.max(0, Math.min(timeMs, durationMs))));
        },
      })}

      {/* Pan slider when zoomed */}
      {zoom > 1 && (
        <input
          type="range"
          min={0}
          max={1}
          step={0.005}
          value={panRatio}
          aria-label={t('speechWaveform.tools.pan')}
          onChange={(event) => setPanRatio(Number(event.currentTarget.value))}
          className="w-full"
        />
      )}

      {/* Deterministic scrub preview strip (zero gameplay/audio/cue side effects) */}
      <div
        className="flex flex-wrap items-center justify-between gap-2 rounded border bg-muted/30 px-2.5 py-1.5 text-xs"
        data-testid="speech-waveform-scrub-preview"
      >
        <div className="min-w-0 flex-1 truncate">
          <span className="font-medium text-foreground">{revealedText}</span>
          <span className="text-muted-foreground/50">{unrevealedText}</span>
        </div>
        <div className="flex flex-wrap items-center gap-2 text-[11px]">
          <Badge variant="outline" className="font-mono text-[10px]">
            {revealedInSpan}/{totalGraphemes}
          </Badge>
          {scrubEvaluation.activeExpressionId && (
            <Badge
              variant="secondary"
              className="text-[10px]"
              data-testid="speech-active-expression"
            >
              {scrubEvaluation.activeExpressionId}
            </Badge>
          )}
          <span className="text-muted-foreground">{t('speechWaveform.preview.noSideEffects')}</span>
        </div>
      </div>

      {audioStatus !== 'ready' && audioStatus !== 'loading' && (
        <p className="text-[11px] text-muted-foreground">
          {t(`speechWaveform.audioStatus.${audioStatus}`)}
        </p>
      )}
      {footer}
    </section>
  );
});
