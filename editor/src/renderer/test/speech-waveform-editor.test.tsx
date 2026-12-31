import { fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vite-plus/test';

import '@/i18n';
import {
  buildUpsertSpeechTrackPatches,
  detectOnsetsAndPeaks,
  evaluateSpeechScrub,
  exportSpeechSidecarJson,
  generateRevealTimingMarkers,
  importSpeechSidecarJson,
  revealPositionAtTime,
  snapTimeMs,
  timeAtGrapheme,
  ZERO_SPEECH_FINGERPRINT,
  visemeSampleWindow,
  withVisemeTrack,
} from '@/components/speech-waveform/speech-waveform-model';
import { SpeechWaveformEditor } from '@/components/speech-waveform/SpeechWaveformEditor';
import { displayedTextLabels } from '../../shared/project-schema/displayed-text';
import type { DialogueLineCue } from '../../shared/project-schema/authoring-dialogues';
import type {
  RevealTimingTrack,
  SpeechSidecar,
} from '../../shared/project-schema/authoring-speech';

const fp = (digit: string) => `xxh3-128:${digit.repeat(32)}`;

function makeTrack(overrides: Partial<RevealTimingTrack> = {}): RevealTimingTrack {
  return {
    dialogue: 'intro',
    line: 'hello',
    voiceCue: 'voice-1',
    textLocale: 'en',
    displayFingerprint: fp('1'),
    spokenFingerprint: fp('2'),
    markers: [
      { timeMs: 0, grapheme: 0, locked: true },
      { timeMs: 500, grapheme: 5 },
      { timeMs: 1000, grapheme: 10, locked: true },
    ],
    ...overrides,
  };
}

function makeSidecar(track = makeTrack()): SpeechSidecar {
  return {
    recording: { fingerprint: fp('0'), durationMs: 1000 },
    revealTimingTracks: [track],
  };
}

const expressionCues: DialogueLineCue[] = [
  {
    id: 'base-expr',
    kind: 'speaker-expression',
    position: { start: 0, order: 0 },
    expressionId: 'neutral',
  },
  {
    id: 'span-smile',
    kind: 'speaker-expression',
    position: { start: 3, end: 7, order: 0 },
    expressionId: 'smile',
  },
  {
    id: 'later-angry',
    kind: 'speaker-expression',
    position: { start: 8, order: 0 },
    expressionId: 'angry',
  },
];

describe('speech waveform model', () => {
  it('rebases only recording ownership and supplies the working keyframe window', () => {
    const sidecar = makeSidecar();
    sidecar.revealTimingTracks.push(
      makeTrack({
        textLocale: 'pt',
        recording: { fingerprint: fp('3'), durationMs: 1000 },
      }),
    );
    const recording = { fingerprint: fp('4'), durationMs: 1000 };
    const keyframes = [
      { timeMs: 100, weights: { aa: 0.5 }, locked: true as const },
      { timeMs: 300, weights: { PP: 1 } },
    ];
    const edited = withVisemeTrack(sidecar, recording, { generator: 'manual', keyframes });
    expect(edited.revealTimingTracks).toEqual([
      { ...sidecar.revealTimingTracks[0], recording: sidecar.recording },
      sidecar.revealTimingTracks[1],
    ]);
    expect(edited.visemeTrack?.keyframes).toEqual(keyframes);
    expect(importSpeechSidecarJson(exportSpeechSidecarJson(edited))).toEqual({
      ok: true,
      sidecar: edited,
    });
    expect([50, 100, 200, 350].map((ms) => visemeSampleWindow(keyframes, ms))).toEqual([
      [],
      [{ timeMs: 100, weights: { aa: 0.5 } }],
      [
        { timeMs: 100, weights: { aa: 0.5 } },
        { timeMs: 300, weights: { PP: 1 } },
      ],
      [],
    ]);
  });

  it('interpolates reveal positions and inverse timestamps consistently with core rules', () => {
    const markers = [
      { timeMs: 100, grapheme: 0 },
      { timeMs: 500, grapheme: 4 },
      { timeMs: 500, grapheme: 6 },
      { timeMs: 1000, grapheme: 11 },
    ];
    expect(revealPositionAtTime(markers, 0)).toBe(0);
    expect(revealPositionAtTime(markers, 300)).toBeCloseTo(2);
    // Equal timestamp resolves to the last marker at that time.
    expect(revealPositionAtTime(markers, 500)).toBe(6);
    expect(revealPositionAtTime(markers, 2000)).toBe(11);
    expect(timeAtGrapheme(markers, 2)).toBe(300);
    expect(timeAtGrapheme(markers, 11)).toBe(1000);
  });

  it('regenerates unlocked intervals while strictly preserving locked markers', () => {
    const peaks = new Float32Array(32);
    for (let i = 4; i < 12; i++) {
      peaks[i * 2] = -0.8;
      peaks[i * 2 + 1] = 0.8;
    }
    const locked = [
      { timeMs: 0, grapheme: 0, locked: true as const },
      { timeMs: 420, grapheme: 6, locked: true as const },
      { timeMs: 1200, grapheme: 14, locked: true as const },
    ];
    const generated = generateRevealTimingMarkers({
      graphemeCount: 14,
      durationMs: 1200,
      peaks,
      lockedMarkers: locked,
    });
    for (const anchor of locked) {
      expect(generated).toContainEqual(anchor);
    }
    for (let i = 1; i < generated.length; i++) {
      expect(generated[i]!.timeMs).toBeGreaterThanOrEqual(generated[i - 1]!.timeMs);
      expect(generated[i]!.grapheme).toBeGreaterThanOrEqual(generated[i - 1]!.grapheme);
    }
  });

  it('detects acoustic onsets and snaps to enabled target kinds', () => {
    const peaks = new Float32Array(40);
    peaks[6 * 2] = -0.9;
    peaks[6 * 2 + 1] = 0.9;
    const analysis = detectOnsetsAndPeaks(peaks, 1000);
    expect(analysis.onsetTimesMs.length).toBeGreaterThan(0);
    expect(analysis.peakTimesMs.length).toBeGreaterThan(0);

    const snapped = snapTimeMs(
      490,
      {
        enabled: true,
        thresholdMs: 30,
        durationMs: 1000,
        onsets: true,
        peaks: true,
        words: true,
        playhead: true,
        cuesAndMarkers: true,
      },
      {
        onsets: [200],
        peaks: [480],
        wordTimes: [510],
        playheadMs: 485,
        cueTimes: [300],
        markerTimes: [700],
      },
    );
    expect(snapped).toEqual({ timeMs: 485, target: 'playhead' });
  });

  it('evaluates reveal and Expression spans deterministically across ordinary, instant, and click-ahead modes', () => {
    const track = makeTrack();
    const ordinary = evaluateSpeechScrub({
      cues: expressionCues,
      markers: track.markers,
      timeMs: 500,
      revealMode: 'ordinary',
      totalGraphemes: 10,
    });
    expect(ordinary.revealedGrapheme).toBe(5);
    expect(ordinary.activeExpressionId).toBe('smile');

    // In instant and click-ahead modes, text completes while temporary Expression spans still follow Voice playhead time.
    for (const revealMode of ['instant', 'click-ahead'] as const) {
      const modeEval = evaluateSpeechScrub({
        cues: expressionCues,
        markers: track.markers,
        timeMs: 500,
        revealMode,
        totalGraphemes: 10,
      });
      expect(modeEval.revealedGrapheme).toBe(10);
      expect(modeEval.activeExpressionId).toBe('smile');

      const afterSpan = evaluateSpeechScrub({
        cues: expressionCues,
        markers: track.markers,
        timeMs: 900,
        revealMode,
        totalGraphemes: 10,
      });
      expect(afterSpan.activeExpressionId).toBe('angry');
    }
  });

  it('round-trips canonical interchange JSON and rejects malformed input', () => {
    const unsorted: SpeechSidecar = {
      recording: { fingerprint: fp('0'), durationMs: 1000 },
      revealTimingTracks: [makeTrack({ dialogue: 'z-dlg' }), makeTrack({ dialogue: 'a-dlg' })],
    };
    const exported = exportSpeechSidecarJson(unsorted);
    const imported = importSpeechSidecarJson(exported);
    expect(imported.ok).toBe(true);
    if (imported.ok) {
      expect(imported.sidecar.revealTimingTracks.map((t) => t.dialogue)).toEqual([
        'a-dlg',
        'z-dlg',
      ]);
    }
    expect(importSpeechSidecarJson('{not json').ok).toBe(false);
    expect(importSpeechSidecarJson(JSON.stringify({ recording: {} })).ok).toBe(false);
  });

  it('declares speechSidecar atomically when creating a new sidecar', () => {
    const patches = buildUpsertSpeechTrackPatches({
      assetId: 'voice-clip',
      existingSidecar: undefined,
      assetHasSidecarFlag: false,
      durationMs: 1000,
      track: makeTrack(),
    });
    expect(patches).toEqual([
      { op: 'add', path: '/assets/voice-clip/data/speechSidecar', value: true },
      expect.objectContaining({
        op: 'add',
        path: '/speech/voice-clip',
        value: expect.objectContaining({
          recording: { fingerprint: ZERO_SPEECH_FINGERPRINT, durationMs: 1000 },
        }),
      }),
    ]);
  });
});

describe('SpeechWaveformEditor component', () => {
  it('binds speech:<asset-id> Save unit, renders stale-track repair actions, and handles generation/discard', () => {
    const staleTrack = makeTrack({
      recording: { fingerprint: fp('f'), durationMs: 900 },
    });
    const onCommitTrack = vi.fn().mockReturnValue(true);
    const onDiscardTrack = vi.fn().mockReturnValue(true);
    const onMarkTrackAdjusted = vi.fn().mockReturnValue(true);
    const onImportSidecar = vi.fn().mockReturnValue(true);
    const onScrub = vi.fn();

    render(
      <SpeechWaveformEditor
        sessionId={null}
        assetId="hero-line"
        assetLabel="Hero Line"
        sidecar={makeSidecar(staleTrack)}
        trackKey={{
          dialogue: 'intro',
          line: 'hello',
          voiceCue: 'voice-1',
          textLocale: 'en',
        }}
        track={staleTrack}
        units={displayedTextLabels('Hello Bob!', 'plain')}
        cues={expressionCues}
        onCommitTrack={onCommitTrack}
        onDiscardTrack={onDiscardTrack}
        onMarkTrackAdjusted={onMarkTrackAdjusted}
        onImportSidecar={onImportSidecar}
        onScrub={onScrub}
      />,
    );

    const root = screen.getByTestId('speech-waveform-editor');
    expect(root.getAttribute('data-save-unit')).toBe('speech:hero-line');
    expect(screen.getByTestId('speech-waveform-stale-banner')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'Adjust manually' }));
    expect(onMarkTrackAdjusted).toHaveBeenCalledTimes(1);

    fireEvent.click(screen.getByRole('button', { name: 'Discard' }));
    expect(onDiscardTrack).toHaveBeenCalledTimes(1);

    fireEvent.click(screen.getByTestId('speech-waveform-generate'));
    expect(onCommitTrack).toHaveBeenCalledTimes(1);
    const generatedTrack = onCommitTrack.mock.calls[0]?.[0] as RevealTimingTrack;
    expect(generatedTrack.recording).toBeUndefined();
    expect(generatedTrack.markers).toContainEqual({ timeMs: 0, grapheme: 0, locked: true });
    expect(onScrub).toHaveBeenCalled();
  });
});
