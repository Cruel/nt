import {
  speechSidecarSchema,
  type RevealTimingMarker,
  type RevealTimingTrack,
  type SpeechRecording,
  type SpeechSidecar,
  type SpeechTrackKey,
  type VisemeTrack,
  type VisemeKeyframe,
} from '../../../shared/project-schema/authoring-speech';
import type { NativeSpeechText } from '../../../main/services/native-authoring-worker-contract';
import type { DialogueLineCue } from '../../../shared/project-schema/authoring-dialogues';
import type { CuePosition } from '../../../shared/project-schema/displayed-text';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import type { JsonPatchOperation } from '@/project/json-patch';

export type SpeechRevealMode = 'ordinary' | 'instant' | 'click-ahead';

export interface SpeechSnapOptions {
  enabled: boolean;
  thresholdMs: number;
  durationMs: number;
  onsets: boolean;
  peaks: boolean;
  words: boolean;
  playhead: boolean;
  cuesAndMarkers: boolean;
}

export interface SpeechSnapTargets {
  onsets: readonly number[];
  peaks: readonly number[];
  wordTimes: readonly number[];
  playheadMs: number | null;
  cueTimes: readonly number[];
  markerTimes: readonly number[];
}

export interface SpeechSnapResult {
  timeMs: number;
  target: 'onset' | 'peak' | 'word' | 'playhead' | 'cue' | 'marker' | null;
}

export interface ProjectedCueRange {
  cueId: string;
  kind: DialogueLineCue['kind'];
  label: string;
  expressionId?: string;
  startGrapheme: number;
  endGrapheme?: number;
  startMs: number;
  endMs?: number;
  isSpan: boolean;
}

export interface SpeechScrubEvaluation {
  timeMs: number;
  revealMode: SpeechRevealMode;
  revealedGrapheme: number;
  activeExpressionSpan: DialogueLineCue | null;
  baselineExpression: DialogueLineCue | null;
  activeExpressionId: string | null;
  weight: number;
}

export interface LinkedDialogueUse {
  dialogueId: string;
  dialogueLabel: string;
  blockId: string;
  lineId: string;
  voiceCueId: string;
  textPreview: string;
  hasTrack: boolean;
  trackLocales: string[];
}

export interface SpeechWaveformAnalysis {
  onsetTimesMs: number[];
  peakTimesMs: number[];
  bucketEnergy: Float32Array;
}

export const DEFAULT_SPEECH_SNAP_OPTIONS: SpeechSnapOptions = {
  enabled: true,
  thresholdMs: 40,
  durationMs: 0,
  onsets: true,
  peaks: true,
  words: true,
  playhead: true,
  cuesAndMarkers: true,
};

export function sameSpeechTrackKey(a: SpeechTrackKey, b: SpeechTrackKey): boolean {
  return (
    a.dialogue === b.dialogue &&
    a.line === b.line &&
    a.voiceCue === b.voiceCue &&
    a.textLocale === b.textLocale
  );
}

/** Whether the host would leave this track out of the game. `text` is null while it is unknown. */
export function isTrackStale(
  track: RevealTimingTrack,
  sidecar: SpeechSidecar,
  text: NativeSpeechText | null,
): boolean {
  if (track.recording) return true;
  return (
    text !== null &&
    (track.displayFingerprint !== text.displayFingerprint ||
      track.spokenFingerprint !== text.spokenFingerprint ||
      sidecar.recording.fingerprint !== text.recordingFingerprint)
  );
}

/** Keeps markers usable when the text they were made for became shorter. */
export function fitTimingMarkers(
  markers: readonly RevealTimingMarker[],
  graphemeCount: number,
): RevealTimingMarker[] {
  const result: RevealTimingMarker[] = [];
  for (const marker of markers) {
    const grapheme = Math.min(marker.grapheme, graphemeCount);
    const previous = result[result.length - 1];
    if (previous && previous.timeMs === marker.timeMs && previous.grapheme === grapheme) continue;
    result.push({ ...marker, grapheme });
  }
  return result;
}

/** Mirrors `noveltea::core::reveal_timing_position`: linear between markers, clamped outside, last wins on equal time. */
export function revealPositionAtTime(
  markers: readonly RevealTimingMarker[],
  timeMs: number,
): number {
  if (markers.length === 0) return 0;
  if (timeMs < markers[0]!.timeMs) return markers[0]!.grapheme;
  for (let index = 1; index < markers.length; index++) {
    const previous = markers[index - 1]!;
    const current = markers[index]!;
    if (timeMs < current.timeMs) {
      const span = current.timeMs - previous.timeMs;
      if (span <= 0) return previous.grapheme;
      return (
        previous.grapheme +
        ((current.grapheme - previous.grapheme) * (timeMs - previous.timeMs)) / span
      );
    }
    if (timeMs === current.timeMs) {
      // Of markers sharing the same timestamp, the last one counts.
      let last = current;
      while (index + 1 < markers.length && markers[index + 1]!.timeMs === timeMs) {
        index++;
        last = markers[index]!;
      }
      return last.grapheme;
    }
  }
  return markers[markers.length - 1]!.grapheme;
}

/** Inverse mapping from a displayed grapheme boundary to an integer millisecond timestamp. */
export function timeAtGrapheme(
  markers: readonly RevealTimingMarker[],
  grapheme: number,
  fallbackDurationMs = 0,
): number {
  if (markers.length === 0) return 0;
  if (grapheme <= markers[0]!.grapheme) return markers[0]!.timeMs;
  for (let index = 1; index < markers.length; index++) {
    const previous = markers[index - 1]!;
    const current = markers[index]!;
    if (grapheme <= current.grapheme) {
      const delta = current.grapheme - previous.grapheme;
      if (delta <= 0) return previous.timeMs;
      const t = (grapheme - previous.grapheme) / delta;
      return Math.round(previous.timeMs + (current.timeMs - previous.timeMs) * t);
    }
  }
  return markers[markers.length - 1]!.timeMs || fallbackDurationMs;
}

/** Deterministic non-ML speech onset and amplitude peak detection over waveform peak buckets. */
export function detectOnsetsAndPeaks(
  peaks: Float32Array | null,
  durationMs: number,
): SpeechWaveformAnalysis {
  if (!peaks || peaks.length < 2 || durationMs <= 0) {
    return { onsetTimesMs: [], peakTimesMs: [], bucketEnergy: new Float32Array(0) };
  }
  const buckets = Math.floor(peaks.length / 2);
  const energy = new Float32Array(buckets);
  let maxEnergy = 0;
  for (let i = 0; i < buckets; i++) {
    const amp = Math.max(Math.abs(peaks[i * 2] ?? 0), Math.abs(peaks[i * 2 + 1] ?? 0));
    energy[i] = amp;
    if (amp > maxEnergy) maxEnergy = amp;
  }
  if (maxEnergy <= 1e-4) {
    return { onsetTimesMs: [], peakTimesMs: [], bucketEnergy: energy };
  }

  const onsetTimesMs: number[] = [];
  const peakTimesMs: number[] = [];
  const activeThreshold = maxEnergy * 0.14;
  const peakThreshold = maxEnergy * 0.35;
  const minSpacingMs = Math.max(45, durationMs / 80);
  let wasActive = false;

  for (let i = 0; i < buckets; i++) {
    const value = energy[i]!;
    const timeMs = Math.round(((i + 0.5) / buckets) * durationMs);
    if (value >= activeThreshold && !wasActive) {
      const prevOnset = onsetTimesMs[onsetTimesMs.length - 1];
      if (prevOnset === undefined || timeMs - prevOnset >= minSpacingMs) {
        onsetTimesMs.push(timeMs);
      }
      wasActive = true;
    } else if (value < activeThreshold * 0.65) {
      wasActive = false;
    }

    const left = energy[i - 1] ?? 0;
    const right = energy[i + 1] ?? 0;
    if (value >= peakThreshold && value >= left && value > right) {
      const prevPeak = peakTimesMs[peakTimesMs.length - 1];
      if (prevPeak === undefined || timeMs - prevPeak >= minSpacingMs) {
        peakTimesMs.push(timeMs);
      }
    }
  }

  return { onsetTimesMs, peakTimesMs, bucketEnergy: energy };
}

/**
 * Generates or partially regenerates monotonic Reveal Timing markers between locked anchors,
 * apportioning graphemes proportionally to detected audio energy when peaks are available.
 */
export function generateRevealTimingMarkers(options: {
  graphemeCount: number;
  durationMs: number;
  cueStartMs?: number;
  peaks?: Float32Array | null;
  lockedMarkers?: readonly RevealTimingMarker[];
}): RevealTimingMarker[] {
  const durationMs = Math.max(1, Math.round(options.durationMs));
  const graphemeCount = Math.max(1, Math.round(options.graphemeCount));
  const startBaseMs = Math.max(0, Math.min(durationMs - 1, Math.round(options.cueStartMs ?? 0)));

  const locked = [...(options.lockedMarkers ?? [])]
    .filter((marker) => marker.locked === true)
    .map((marker) => ({
      timeMs: Math.max(0, Math.min(durationMs, Math.round(marker.timeMs))),
      grapheme: Math.max(0, Math.min(graphemeCount, Math.round(marker.grapheme))),
      locked: true as const,
    }))
    .sort((a, b) => a.timeMs - b.timeMs || a.grapheme - b.grapheme);

  // Build ordered anchors starting at (startBaseMs, 0) and ending at (durationMs, graphemeCount)
  // unless locked markers already bound the edges.
  const anchors: RevealTimingMarker[] = [];
  if (locked.length === 0 || locked[0]!.grapheme > 0) {
    const firstTime = locked[0]?.timeMs ?? durationMs;
    anchors.push({ timeMs: Math.min(startBaseMs, firstTime), grapheme: 0 });
  }
  for (const marker of locked) {
    const prev = anchors[anchors.length - 1];
    if (
      prev &&
      (marker.timeMs < prev.timeMs ||
        marker.grapheme < prev.grapheme ||
        (marker.timeMs === prev.timeMs && marker.grapheme === prev.grapheme))
    ) {
      continue;
    }
    anchors.push(marker);
  }
  const last = anchors[anchors.length - 1];
  if (!last || last.grapheme < graphemeCount) {
    anchors.push({
      timeMs: last ? Math.max(last.timeMs, durationMs) : durationMs,
      grapheme: graphemeCount,
    });
  }
  if (anchors.length === 1) {
    anchors.push({ timeMs: durationMs, grapheme: graphemeCount });
  }

  const analysis = detectOnsetsAndPeaks(options.peaks ?? null, durationMs);
  const buckets = analysis.bucketEnergy.length;
  const result: RevealTimingMarker[] = [];

  for (let i = 0; i < anchors.length - 1; i++) {
    const a = anchors[i]!;
    const b = anchors[i + 1]!;
    result.push(a);

    const gSpan = b.grapheme - a.grapheme;
    const tSpan = b.timeMs - a.timeMs;
    const intermediateCount = Math.min(Math.max(0, gSpan - 1), Math.floor(tSpan / 180));
    if (intermediateCount <= 0 || tSpan <= 1 || gSpan <= 1) continue;

    // Integrate acoustic energy (with a floor so silence still advances smoothly).
    const weights: number[] = [];
    let totalWeight = 0;
    const steps = Math.max(2, intermediateCount + 1);
    for (let s = 0; s < steps; s++) {
      const segStart = a.timeMs + (tSpan * s) / steps;
      const segEnd = a.timeMs + (tSpan * (s + 1)) / steps;
      let energySum = 0;
      let samples = 0;
      if (buckets > 0) {
        const b0 = Math.max(0, Math.floor((segStart / durationMs) * buckets));
        const b1 = Math.min(buckets, Math.ceil((segEnd / durationMs) * buckets));
        for (let k = b0; k < b1; k++) {
          energySum += analysis.bucketEnergy[k]!;
          samples++;
        }
      }
      const w = 0.25 + (samples > 0 ? energySum / samples : 0.5);
      weights.push(w);
      totalWeight += w;
    }

    let accum = 0;
    let prevTime = a.timeMs;
    let prevGrapheme = a.grapheme;
    for (let s = 0; s < steps - 1; s++) {
      accum += weights[s]!;
      const ratio = totalWeight > 0 ? accum / totalWeight : (s + 1) / steps;
      const timeMs = Math.max(
        prevTime + 1,
        Math.min(b.timeMs - (steps - 1 - s), Math.round(a.timeMs + tSpan * ((s + 1) / steps))),
      );
      const grapheme = Math.max(
        prevGrapheme + 1,
        Math.min(b.grapheme - (steps - 1 - s), Math.round(a.grapheme + gSpan * ratio)),
      );
      if (
        timeMs > prevTime &&
        timeMs < b.timeMs &&
        grapheme > prevGrapheme &&
        grapheme < b.grapheme
      ) {
        result.push({ timeMs, grapheme });
        prevTime = timeMs;
        prevGrapheme = grapheme;
      }
    }
  }
  result.push(anchors[anchors.length - 1]!);
  return result;
}

export function isValidMarkerSequence(
  markers: readonly RevealTimingMarker[],
  durationMs: number,
): boolean {
  if (markers.length < 2) return false;
  for (let i = 0; i < markers.length; i++) {
    const m = markers[i]!;
    if (
      !Number.isInteger(m.timeMs) ||
      !Number.isInteger(m.grapheme) ||
      m.timeMs < 0 ||
      m.timeMs > durationMs ||
      m.grapheme < 0
    ) {
      return false;
    }
    if (i > 0) {
      const prev = markers[i - 1]!;
      if (
        m.timeMs < prev.timeMs ||
        m.grapheme < prev.grapheme ||
        (m.timeMs === prev.timeMs && m.grapheme === prev.grapheme)
      ) {
        return false;
      }
    }
  }
  return true;
}

export function addTimingMarker(
  markers: readonly RevealTimingMarker[],
  timeMs: number,
  grapheme: number,
  durationMs: number,
): RevealTimingMarker[] | null {
  const clampedTime = Math.max(0, Math.min(durationMs, Math.round(timeMs)));
  const clampedGrapheme = Math.max(0, Math.round(grapheme));
  const next = [...markers, { timeMs: clampedTime, grapheme: clampedGrapheme }].sort(
    (a, b) => a.timeMs - b.timeMs || a.grapheme - b.grapheme,
  );
  return isValidMarkerSequence(next, durationMs) ? next : null;
}

export function moveTimingMarker(
  markers: readonly RevealTimingMarker[],
  index: number,
  nextTimeMs: number,
  nextGrapheme: number,
  durationMs: number,
): RevealTimingMarker[] | null {
  const target = markers[index];
  if (!target || target.locked) return null;
  const prev = markers[index - 1];
  const next = markers[index + 1];
  const minTime = prev ? prev.timeMs : 0;
  const maxTime = next ? next.timeMs : durationMs;
  const minGrapheme = prev ? prev.grapheme : 0;
  const maxGrapheme = next ? next.grapheme : 1_000_000;
  const updated: RevealTimingMarker = {
    timeMs: Math.max(minTime, Math.min(maxTime, Math.round(nextTimeMs))),
    grapheme: Math.max(minGrapheme, Math.min(maxGrapheme, Math.round(nextGrapheme))),
  };
  const copy = markers.map((marker, at) => (at === index ? updated : marker));
  return isValidMarkerSequence(copy, durationMs) ? copy : null;
}

export function deleteTimingMarker(
  markers: readonly RevealTimingMarker[],
  index: number,
): RevealTimingMarker[] | null {
  if (markers.length <= 2) return null;
  const target = markers[index];
  if (!target || target.locked) return null;
  return markers.filter((_, at) => at !== index);
}

export function toggleTimingMarkerLock(
  markers: readonly RevealTimingMarker[],
  index: number,
): RevealTimingMarker[] {
  return markers.map((marker, at) => {
    if (at !== index) return marker;
    return marker.locked
      ? { timeMs: marker.timeMs, grapheme: marker.grapheme }
      : { timeMs: marker.timeMs, grapheme: marker.grapheme, locked: true as const };
  });
}

export function snapTimeMs(
  rawMs: number,
  options: SpeechSnapOptions,
  targets: SpeechSnapTargets,
): SpeechSnapResult {
  const clamped = Math.max(0, Math.min(options.durationMs, Math.round(rawMs)));
  if (!options.enabled || options.thresholdMs <= 0) {
    return { timeMs: clamped, target: null };
  }
  const candidates: Array<{ timeMs: number; target: NonNullable<SpeechSnapResult['target']> }> = [];
  if (options.playhead && targets.playheadMs !== null) {
    candidates.push({ timeMs: Math.round(targets.playheadMs), target: 'playhead' });
  }
  if (options.cuesAndMarkers) {
    for (const timeMs of targets.markerTimes) candidates.push({ timeMs, target: 'marker' });
    for (const timeMs of targets.cueTimes) candidates.push({ timeMs, target: 'cue' });
  }
  if (options.words) {
    for (const timeMs of targets.wordTimes) candidates.push({ timeMs, target: 'word' });
  }
  if (options.onsets) {
    for (const timeMs of targets.onsets) candidates.push({ timeMs, target: 'onset' });
  }
  if (options.peaks) {
    for (const timeMs of targets.peaks) candidates.push({ timeMs, target: 'peak' });
  }

  let best: SpeechSnapResult = { timeMs: clamped, target: null };
  let bestDistance = options.thresholdMs + 1;
  for (const candidate of candidates) {
    const distance = Math.abs(candidate.timeMs - clamped);
    if (distance < bestDistance) {
      bestDistance = distance;
      best = {
        timeMs: Math.max(0, Math.min(options.durationMs, Math.round(candidate.timeMs))),
        target: candidate.target,
      };
    }
  }
  return best;
}

/** Word boundary grapheme indices derived from displayed unit labels. */
export function wordBoundaryGraphemes(units: readonly string[]): number[] {
  const boundaries: number[] = [];
  if (units.length > 0) boundaries.push(0);
  for (let i = 1; i < units.length; i++) {
    const prev = units[i - 1] ?? '';
    const curr = units[i] ?? '';
    if (/\s/u.test(prev) && !/\s/u.test(curr)) {
      boundaries.push(i);
    }
  }
  if (units.length > 0 && boundaries[boundaries.length - 1] !== units.length) {
    boundaries.push(units.length);
  }
  return boundaries;
}

export function projectCueRanges(
  cues: readonly DialogueLineCue[],
  markers: readonly RevealTimingMarker[],
  spanStart: number,
  durationMs: number,
): ProjectedCueRange[] {
  return cues.map((cue) => {
    const startMs = Math.max(
      0,
      Math.min(durationMs, timeAtGrapheme(markers, cue.position.start - spanStart, durationMs)),
    );
    const isSpan = cue.position.end !== undefined;
    const endMs = isSpan
      ? Math.max(
          startMs,
          Math.min(durationMs, timeAtGrapheme(markers, cue.position.end! - spanStart, durationMs)),
        )
      : undefined;
    return {
      cueId: cue.id,
      kind: cue.kind,
      label: cue.kind === 'speaker-expression' ? cue.expressionId : cue.id,
      ...(cue.kind === 'speaker-expression' ? { expressionId: cue.expressionId } : {}),
      startGrapheme: cue.position.start,
      ...(isSpan ? { endGrapheme: cue.position.end } : {}),
      startMs,
      ...(endMs !== undefined ? { endMs } : {}),
      isSpan,
    };
  });
}

/**
 * Deterministically evaluates ActiveText reveal and active Character Expression at `timeMs`
 * without dispatching any gameplay, cue, or audio side effects.
 * Matches ADR 0028: in `instant` and `click-ahead` modes, text completes while temporary
 * Expression spans still evaluate at the Voice playhead time.
 */
export function evaluateSpeechScrub(options: {
  cues: readonly DialogueLineCue[];
  markers: readonly RevealTimingMarker[];
  timeMs: number;
  revealMode: SpeechRevealMode;
  /** Length of the Voice Cue's span, and where it starts in the Line. */
  totalGraphemes: number;
  spanStart?: number;
  lineGraphemes?: number;
}): SpeechScrubEvaluation {
  const { cues, markers, timeMs, revealMode, totalGraphemes } = options;
  // Markers hold recording times and count from the start of the span. Cues count from the Line.
  const spanStart = options.spanStart ?? 0;
  const spanEnd = spanStart + totalGraphemes;
  const lineEnd = options.lineGraphemes ?? spanEnd;
  if (
    !Number.isFinite(timeMs) ||
    totalGraphemes <= 0 ||
    spanEnd > lineEnd ||
    markers.length < 2 ||
    markers.some((marker, index) => {
      const previous = markers[index - 1];
      return (
        marker.grapheme > totalGraphemes ||
        (previous !== undefined &&
          (marker.grapheme < previous.grapheme ||
            marker.timeMs < previous.timeMs ||
            (marker.timeMs === previous.timeMs && marker.grapheme === previous.grapheme)))
      );
    })
  ) {
    return {
      timeMs,
      revealMode,
      revealedGrapheme: 0,
      activeExpressionSpan: null,
      baselineExpression: null,
      activeExpressionId: null,
      weight: 1,
    };
  }
  const spanGrapheme = revealPositionAtTime(markers, timeMs);
  const voiceGrapheme = spanStart + spanGrapheme;
  const revealedGrapheme =
    revealMode === 'ordinary' ? spanStart + Math.floor(spanGrapheme) : lineEnd;

  // Latest durable baseline point expression at or before the revealed position.
  let baselineExpression: DialogueLineCue | null = null;
  let baselinePos = -1;
  let baselineOrder = -1;
  for (const cue of cues) {
    if (cue.kind !== 'speaker-expression' || cue.position.end !== undefined) continue;
    const order = cue.position.order ?? 0;
    if (
      cue.position.start <= revealedGrapheme &&
      (cue.position.start > baselinePos ||
        (cue.position.start === baselinePos && order >= baselineOrder))
    ) {
      baselineExpression = cue;
      baselinePos = cue.position.start;
      baselineOrder = order;
    }
  }

  // A span crossing this Voice follows the recording. Other spans follow logical reveal.
  let activeExpressionSpan: DialogueLineCue | null = null;
  for (const cue of cues) {
    const { start, end } = cue.position;
    if (cue.kind !== 'speaker-expression' || end === undefined || end > lineEnd) continue;
    if (start < spanEnd && spanStart < end) {
      if (start <= voiceGrapheme && voiceGrapheme < end) {
        activeExpressionSpan = cue;
        break;
      }
    } else if (!activeExpressionSpan && start <= revealedGrapheme && revealedGrapheme < end) {
      activeExpressionSpan = cue;
    }
  }

  const chosen = activeExpressionSpan ?? baselineExpression;
  return {
    timeMs,
    revealMode,
    revealedGrapheme,
    activeExpressionSpan,
    baselineExpression,
    activeExpressionId: chosen && chosen.kind === 'speaker-expression' ? chosen.expressionId : null,
    weight: chosen?.kind === 'speaker-expression' ? (chosen.weight ?? 1) : 1,
  };
}

export function findLinkedDialogueUses(
  project: Pick<AuthoringProject, 'dialogues' | 'speech'>,
  audioAssetId: string,
): LinkedDialogueUse[] {
  const tracks = project.speech?.[audioAssetId]?.revealTimingTracks ?? [];
  const uses = new Map<string, LinkedDialogueUse>();
  for (const [dialogueId, record] of Object.entries(project.dialogues ?? {})) {
    const data = record?.data;
    if (!data || !Array.isArray(data.blocks)) continue;
    for (const block of data.blocks) {
      if (block.type !== 'sequence') continue;
      for (const segment of block.segments) {
        if (segment.type !== 'line') continue;
        for (const cue of segment.cues) {
          if (cue.kind !== 'voice') continue;
          const refId =
            cue.asset && typeof cue.asset === 'object' && '$ref' in cue.asset
              ? (cue.asset as { $ref?: { id?: string } }).$ref?.id
              : undefined;
          if (refId !== audioAssetId) continue;
          const key = `${dialogueId}\0${segment.id}\0${cue.id}`;
          const matchingLocales = tracks
            .filter(
              (track) =>
                track.dialogue === dialogueId &&
                track.line === segment.id &&
                track.voiceCue === cue.id,
            )
            .map((track) => track.textLocale);
          const textPreview =
            segment.text.source.kind === 'inline'
              ? segment.text.source.text
              : segment.text.source.kind === 'localized'
                ? segment.text.source.key
                : segment.text.source.source;
          uses.set(key, {
            dialogueId,
            dialogueLabel: record.label || dialogueId,
            blockId: block.id,
            lineId: segment.id,
            voiceCueId: cue.id,
            textPreview,
            hasTrack: matchingLocales.length > 0,
            trackLocales: matchingLocales,
          });
        }
      }
    }
  }
  return [...uses.values()];
}

function canonicalizeMarkers(markers: readonly RevealTimingMarker[]): RevealTimingMarker[] {
  return markers.map((marker) => ({
    timeMs: marker.timeMs,
    grapheme: marker.grapheme,
    ...(marker.locked ? { locked: true as const } : {}),
  }));
}

function canonicalizeVisemeTrack(track: VisemeTrack): VisemeTrack {
  return {
    generator: track.generator,
    ...(track.recording
      ? {
          recording: {
            fingerprint: track.recording.fingerprint,
            durationMs: track.recording.durationMs,
          },
        }
      : {}),
    keyframes: track.keyframes.map((kf) => ({
      timeMs: kf.timeMs,
      weights: kf.weights,
      ...(kf.locked ? { locked: true as const } : {}),
    })),
  };
}

/**
 * Exports a Speech Sidecar in the exact canonical interchange JSON contract shared with the CLI
 * (`canonical_speech_sidecar` in `tools/project_authoring/speech_semantics.cpp`).
 */
export function exportSpeechSidecarJson(sidecar: SpeechSidecar): string {
  const validated = speechSidecarSchema.parse(sidecar);
  const sortedTracks = [...validated.revealTimingTracks]
    .sort((a, b) => {
      if (a.dialogue !== b.dialogue) return a.dialogue < b.dialogue ? -1 : 1;
      if (a.line !== b.line) return a.line < b.line ? -1 : 1;
      if (a.voiceCue !== b.voiceCue) return a.voiceCue < b.voiceCue ? -1 : 1;
      return a.textLocale < b.textLocale ? -1 : a.textLocale > b.textLocale ? 1 : 0;
    })
    .map((track) => ({
      dialogue: track.dialogue,
      line: track.line,
      voiceCue: track.voiceCue,
      textLocale: track.textLocale,
      displayFingerprint: track.displayFingerprint,
      spokenFingerprint: track.spokenFingerprint,
      ...(track.recording
        ? {
            recording: {
              fingerprint: track.recording.fingerprint,
              durationMs: track.recording.durationMs,
            },
          }
        : {}),
      markers: canonicalizeMarkers(track.markers),
    }));

  const canonical: SpeechSidecar = {
    recording: {
      fingerprint: validated.recording.fingerprint,
      durationMs: validated.recording.durationMs,
    },
    revealTimingTracks: sortedTracks,
    ...(validated.visemeTrack
      ? { visemeTrack: canonicalizeVisemeTrack(validated.visemeTrack) }
      : {}),
  };
  return `${JSON.stringify(canonical, null, 2)}\n`;
}

export type SpeechSidecarImportResult =
  | { ok: true; sidecar: SpeechSidecar }
  | { ok: false; error: string };

/** Strictly parses and validates an imported Speech Sidecar JSON payload. */
export function importSpeechSidecarJson(rawText: string): SpeechSidecarImportResult {
  let parsed: unknown;
  try {
    parsed = JSON.parse(rawText);
  } catch (error) {
    return {
      ok: false,
      error: error instanceof Error ? error.message : 'Invalid JSON syntax.',
    };
  }
  const result = speechSidecarSchema.safeParse(parsed);
  if (!result.success) {
    const first = result.error.issues[0];
    return {
      ok: false,
      error: first ? `${first.path.join('.') || 'sidecar'}: ${first.message}` : 'Invalid sidecar.',
    };
  }
  return { ok: true, sidecar: result.data };
}

/** Builds RFC 6902 patches to upsert one track in `speech/<asset-id>.json` (declaring `speechSidecar: true` atomically when new). */
export function buildUpsertSpeechTrackPatches(options: {
  assetId: string;
  existingSidecar: SpeechSidecar | undefined;
  assetHasSidecarFlag: boolean;
  /** The recording that the track was made or accepted for. */
  recording: SpeechRecording;
  track: RevealTimingTrack;
}): JsonPatchOperation[] {
  const { assetId, existingSidecar, assetHasSidecarFlag, recording, track } = options;
  if (!existingSidecar) {
    const sidecar: SpeechSidecar = {
      recording,
      revealTimingTracks: [track],
    };
    const patches: JsonPatchOperation[] = [];
    if (!assetHasSidecarFlag) {
      patches.push({
        op: 'add',
        path: buildJsonPointer(['assets', assetId, 'data', 'speechSidecar']),
        value: true,
      });
    }
    patches.push({
      op: 'add',
      path: buildJsonPointer(['speech', assetId]),
      value: toJsonValue(sidecar),
    });
    return patches;
  }

  const index = existingSidecar.revealTimingTracks.findIndex((candidate) =>
    sameSpeechTrackKey(candidate, track),
  );
  const nextTracks =
    index >= 0
      ? existingSidecar.revealTimingTracks.map((candidate, at) =>
          at === index ? track : candidate,
        )
      : [...existingSidecar.revealTimingTracks, track];
  const former = existingSidecar.recording;
  if (former.fingerprint !== recording.fingerprint) {
    // Other tracks stay stale: each names the recording it was made for until that one returns.
    const rebase = <T extends { recording?: SpeechRecording }>(other: T): T => {
      const { recording: own = former, ...rest } = other;
      return (own.fingerprint === recording.fingerprint ? rest : { ...rest, recording: own }) as T;
    };
    return [
      {
        op: 'replace',
        path: buildJsonPointer(['speech', assetId]),
        value: toJsonValue({
          ...existingSidecar,
          recording,
          revealTimingTracks: nextTracks.map((candidate) =>
            candidate === track ? track : rebase(candidate),
          ),
          ...(existingSidecar.visemeTrack
            ? { visemeTrack: rebase(existingSidecar.visemeTrack) }
            : {}),
        }),
      },
    ];
  }
  return [
    {
      op: 'replace',
      path: buildJsonPointer(['speech', assetId, 'revealTimingTracks']),
      value: toJsonValue(nextTracks),
    },
  ];
}

export function buildReplaceSpeechSidecarPatches(options: {
  assetId: string;
  existingSidecar: SpeechSidecar | undefined;
  assetHasSidecarFlag: boolean;
  sidecar: SpeechSidecar;
}): JsonPatchOperation[] {
  const { assetId, existingSidecar, assetHasSidecarFlag, sidecar } = options;
  const patches: JsonPatchOperation[] = [];
  if (!existingSidecar && !assetHasSidecarFlag) {
    patches.push({
      op: 'add',
      path: buildJsonPointer(['assets', assetId, 'data', 'speechSidecar']),
      value: true,
    });
  }
  patches.push({
    op: existingSidecar ? 'replace' : 'add',
    path: buildJsonPointer(['speech', assetId]),
    value: toJsonValue(sidecar),
  });
  return patches;
}

export function buildDiscardSpeechTrackPatches(
  assetId: string,
  existingSidecar: SpeechSidecar,
  key: SpeechTrackKey,
): JsonPatchOperation[] {
  const nextTracks = existingSidecar.revealTimingTracks.filter(
    (track) => !sameSpeechTrackKey(track, key),
  );
  return [
    {
      op: 'replace',
      path: buildJsonPointer(['speech', assetId, 'revealTimingTracks']),
      value: toJsonValue(nextTracks),
    },
  ];
}

/** Updates one cue's position cleanly while keeping point Expression cues free of fade fields. */
export function updatedCuePosition(cue: DialogueLineCue, position: CuePosition): DialogueLineCue {
  if (cue.kind !== 'speaker-expression' || position.end !== undefined) return { ...cue, position };
  const { fadeInMs: _in, fadeOutMs: _out, easing: _easing, ...point } = cue;
  return { ...point, position };
}

/** An audition needs only the source keyframes that bracket its playhead. */
export function visemeSampleWindow(
  frames: readonly VisemeKeyframe[],
  timeMs: number,
): Pick<VisemeKeyframe, 'timeMs' | 'weights'>[] {
  let start = 0;
  let end = frames.length;
  while (start < end) {
    const mid = Math.floor((start + end) / 2);
    if (frames[mid]!.timeMs < timeMs) start = mid + 1;
    else end = mid;
  }
  const after = frames[start];
  if (!after) return [];
  const before = frames[start - 1];
  const selected = after.timeMs === timeMs ? [after] : before ? [before, after] : [];
  return selected.map(({ timeMs, weights }) => ({ timeMs, weights }));
}

/** Rebase recording ownership only where required, preserving every Reveal Timing Track. */
export function withVisemeTrack(
  sidecar: SpeechSidecar | undefined,
  recording: SpeechRecording,
  track: VisemeTrack | undefined,
  trackRecording: SpeechRecording = recording,
): SpeechSidecar {
  const reveals = sidecar?.revealTimingTracks ?? [];
  const sameRecording = [
    sidecar?.recording,
    ...reveals.map((reveal) => reveal.recording),
    track && trackRecording,
  ].filter((known) => known?.fingerprint === recording.fingerprint);
  // Match the native Speech Sidecar's duration tolerance for the same recording.
  if (sameRecording.some((known) => Math.abs(known!.durationMs - recording.durationMs) > 50))
    throw new Error('Speech recording durations do not match.');
  const durationMs = Math.max(
    recording.durationMs,
    ...sameRecording.map((known) => known!.durationMs),
  );
  const revealTimingTracks = reveals.map((reveal) => {
    const owner = reveal.recording ?? sidecar!.recording;
    if (owner.fingerprint !== recording.fingerprint)
      return reveal.recording ? reveal : { ...reveal, recording: owner };
    if (!reveal.recording) return reveal;
    const { recording: _recording, ...current } = reveal;
    return current;
  });
  const next: SpeechSidecar = { recording: { ...recording, durationMs }, revealTimingTracks };
  if (track) {
    const { recording: _recording, ...content } = track;
    next.visemeTrack =
      trackRecording.fingerprint === recording.fingerprint
        ? content
        : { ...content, recording: trackRecording };
  }
  return speechSidecarSchema.parse(next);
}
