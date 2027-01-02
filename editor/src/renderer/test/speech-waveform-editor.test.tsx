import { useEffect } from 'react';
import { fireEvent, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vite-plus/test';

import '@/i18n';
import {
  buildUpsertSpeechTrackPatches,
  detectOnsetsAndPeaks,
  evaluateSpeechScrub,
  exportSpeechSidecarJson,
  generateRevealTimingMarkers,
  importSpeechSidecarJson,
  projectCueRanges,
  revealPositionAtTime,
  snapTimeMs,
  timeAtGrapheme,
  visemeSampleWindow,
  withVisemeTrack,
} from '@/components/speech-waveform/speech-waveform-model';
import { SpeechWaveformEditor } from '@/components/speech-waveform/SpeechWaveformEditor';
import { CharacterAuditionPicker } from '@/components/speech-waveform/CharacterAuditionPicker';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import type { CharacterPreviewInputs } from '../../shared/focused-preview-contracts';

const mockSetFocusedPreviewSampleTime = vi.fn().mockResolvedValue(undefined);

vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: ({
    root,
    inputs,
    onLease,
    onFocusedDocumentApplied,
  }: {
    root?: { kind: string; recordId: string };
    inputs?: CharacterPreviewInputs;
    onLease?: (
      lease: {
        send: (
          fn: (controller: {
            setFocusedPreviewSampleTime: typeof mockSetFocusedPreviewSampleTime;
          }) => Promise<void>,
        ) => Promise<void>;
      } | null,
    ) => void;
    onFocusedDocumentApplied?: (result: {
      disposition: 'applied';
      sampleGeneration: number;
    }) => void;
  }) => {
    useEffect(() => {
      onLease?.({
        send: (fn) => fn({ setFocusedPreviewSampleTime: mockSetFocusedPreviewSampleTime }),
      });
      return () => onLease?.(null);
    }, [onLease]);
    useEffect(() => {
      onFocusedDocumentApplied?.({ disposition: 'applied', sampleGeneration: 7 });
    }, [inputs, onFocusedDocumentApplied]);
    return (
      <div
        data-testid="audition-derived-preview"
        data-preview-kind={root?.kind ?? 'legacy'}
        data-record-id={root?.recordId ?? ''}
        data-inputs={JSON.stringify(inputs)}
      />
    );
  },
}));
import type { DialogueLineCue } from '../../shared/project-schema/authoring-dialogues';
import { displayedTextLabels } from '../../shared/project-schema/displayed-text';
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
    weight: 0.6,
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

  it('agrees with the native scrub for a mid-Line Voice and pronunciation overrides', () => {
    const lineGraphemes = displayedTextLabels(
      'ab[say="telephone"]cd[/say]efghij',
      'active-text',
    ).length;
    expect(lineGraphemes).toBe(10);
    const markers = [
      { timeMs: 2000, grapheme: 0 },
      { timeMs: 3000, grapheme: 5 },
    ];
    const sample = (timeMs: number, revealMode: 'ordinary' | 'instant' | 'click-ahead') =>
      evaluateSpeechScrub({
        cues: expressionCues,
        markers,
        timeMs,
        revealMode,
        totalGraphemes: 5,
        spanStart: 4,
        lineGraphemes,
      });
    for (const mode of ['ordinary', 'instant', 'click-ahead'] as const) {
      const first = sample(2400, mode);
      expect(first).toMatchObject({
        revealedGrapheme: mode === 'ordinary' ? 6 : 10,
        baselineExpression: { expressionId: mode === 'ordinary' ? 'neutral' : 'angry' },
        activeExpressionSpan: { expressionId: 'smile' },
        weight: 0.6,
      });
      expect(sample(3000, mode)).toMatchObject({
        revealedGrapheme: mode === 'ordinary' ? 9 : 10,
        activeExpressionId: 'angry',
        activeExpressionSpan: null,
        weight: 1,
      });
      expect(sample(0, mode).activeExpressionId).toBe('smile');
      expect(sample(2400, mode)).toEqual(first);
      expect(
        evaluateSpeechScrub({
          cues: [
            ...expressionCues,
            {
              id: 'tail-cue',
              kind: 'speaker-expression',
              position: { start: 9, end: 10, order: 0 },
              expressionId: 'tail',
              weight: 0.4,
            },
          ],
          markers: [
            { timeMs: 250, grapheme: 0 },
            { timeMs: 550, grapheme: 1 },
          ],
          timeMs: 250,
          revealMode: mode,
          totalGraphemes: 1,
          spanStart: 9,
          lineGraphemes,
        }),
      ).toMatchObject({
        revealedGrapheme: mode === 'ordinary' ? 9 : 10,
        baselineExpression: { expressionId: 'angry' },
        activeExpressionId: 'tail',
        weight: 0.4,
      });
      expect(
        evaluateSpeechScrub({
          cues: expressionCues,
          markers: [],
          timeMs: 2400,
          revealMode: mode,
          totalGraphemes: 5,
          spanStart: 4,
          lineGraphemes,
        }),
      ).toMatchObject({ revealedGrapheme: 0, activeExpressionId: null });
    }
    expect(projectCueRanges(expressionCues, markers, 4, 3000)[1]).toMatchObject({
      startMs: 2000,
      endMs: 2600,
    });
  });

  it('keeps the other tracks stale when one is accepted for a new recording', () => {
    const other = makeTrack({ textLocale: 'fr' });
    const accepted = makeTrack();
    const recording = { fingerprint: fp('b'), durationMs: 1200 };
    const [patch] = buildUpsertSpeechTrackPatches({
      assetId: 'voice-clip',
      existingSidecar: {
        recording: { fingerprint: fp('0'), durationMs: 1000 },
        revealTimingTracks: [accepted, other],
      },
      assetHasSidecarFlag: true,
      recording,
      track: accepted,
    });
    expect(patch).toMatchObject({
      op: 'replace',
      path: '/speech/voice-clip',
      value: {
        recording,
        revealTimingTracks: [
          accepted,
          { ...other, recording: { fingerprint: fp('0'), durationMs: 1000 } },
        ],
      },
    });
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
      recording: { fingerprint: fp('a'), durationMs: 1000 },
      track: makeTrack(),
    });
    expect(patches).toEqual([
      { op: 'add', path: '/assets/voice-clip/data/speechSidecar', value: true },
      expect.objectContaining({
        op: 'add',
        path: '/speech/voice-clip',
        value: expect.objectContaining({
          recording: { fingerprint: fp('a'), durationMs: 1000 },
        }),
      }),
    ]);
  });
});

describe('SpeechWaveformEditor component', () => {
  it('repairs a stale track with the text and recording reported by the host', async () => {
    const staleTrack = makeTrack({ displayFingerprint: fp('9') });
    const text = {
      units: Array.from('Hi Bob!!'),
      spanStart: 0,
      lineLength: 8,
      displayFingerprint: fp('1'),
      spokenFingerprint: fp('2'),
      recordingFingerprint: fp('0'),
    };
    Object.defineProperty(window, 'noveltea', {
      configurable: true,
      value: {
        nativeProjectSpeechText: async () => ({
          workingRevision: 1,
          speechText: text,
          error: null,
        }),
      },
    });
    const onCommitTrack = vi.fn().mockReturnValue(true);
    const onDiscardTrack = vi.fn().mockReturnValue(true);
    render(
      <SpeechWaveformEditor
        sessionId="project-session"
        assetId="hero-line"
        assetLabel="Hero Line"
        sidecar={makeSidecar(staleTrack)}
        trackKey={{ dialogue: 'intro', line: 'hello', voiceCue: 'voice-1', textLocale: 'en' }}
        track={staleTrack}
        cues={expressionCues}
        onCommitTrack={onCommitTrack}
        onDiscardTrack={onDiscardTrack}
        onImportSidecar={vi.fn()}
      />,
    );

    const root = screen.getByTestId('speech-waveform-editor');
    expect(root.getAttribute('data-save-unit')).toBe('speech:hero-line');
    // The recording matches, so only the host can tell that the text changed.
    expect(await screen.findByTestId('speech-waveform-stale-banner')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'Discard' }));
    expect(onDiscardTrack).toHaveBeenCalledTimes(1);

    fireEvent.click(screen.getByRole('button', { name: 'Adjust manually' }));
    fireEvent.click(screen.getByTestId('speech-waveform-generate'));
    await waitFor(() => expect(onCommitTrack).toHaveBeenCalledTimes(2));
    const [adjusted, generated] = onCommitTrack.mock.calls.map(
      ([track]) => track as RevealTimingTrack,
    );
    for (const track of [adjusted!, generated!]) {
      expect(track).toMatchObject({ displayFingerprint: fp('1'), spokenFingerprint: fp('2') });
      expect(track.markers.at(-1)?.grapheme).toBe(8);
    }
    expect(adjusted!.markers[1]).toEqual({ timeMs: 500, grapheme: 5 });
    // Locks were made for the old text.
    expect(generated!.markers.some((marker) => marker.locked)).toBe(false);
    expect(onCommitTrack.mock.calls[0]?.[2]).toEqual({ fingerprint: fp('0'), durationMs: 1000 });
  });

  it('requests head framing and forwards continuous playback flag when auditioning a 3D Character', async () => {
    mockSetFocusedPreviewSampleTime.mockClear();
    const project = createAuthoringProject();
    const baseCharacter = defaultCharacterData('Iris');
    const characterData = {
      ...baseCharacter,
      defaults: { ...baseCharacter.defaults, profileId: 'world', expressionId: 'neutral' },
      profiles: [
        {
          id: 'world',
          label: 'World',
          kind: 'model-3d' as const,
          asset: { $ref: { collection: 'assets' as const, id: 'hero-model' } },
          defaultPoseId: 'rest',
          poses: [{ id: 'rest', label: 'Rest' }],
          automaticAnimations: { blink: null, speaking: null },
        },
      ],
    };
    project.characters = {
      iris: { id: 'iris', label: 'Iris', data: characterData },
    };
    const track = {
      generator: 'manual' as const,
      keyframes: [{ timeMs: 100, weights: { aa: 1 } }],
    };
    const seek = vi.fn();
    const { rerender } = render(
      <CharacterAuditionPicker
        ownerTabId="tab:asset-detail:assets:voice-1"
        project={project}
        position={{
          timeMs: 150,
          viewStartMs: 0,
          viewEndMs: 1000,
          rms: 0.4,
          playing: false,
          recording: null,
          contentHash: null,
          seek,
        }}
        track={track}
      />,
    );
    const user = userEvent.setup();
    await user.click(screen.getByRole('combobox', { name: 'Character' }));
    await user.click(await screen.findByRole('option', { name: 'Iris' }));
    const preview = await screen.findByTestId('audition-derived-preview');
    expect(preview).toHaveAttribute('data-preview-kind', 'character-preview');
    expect(preview).toHaveAttribute('data-record-id', 'iris');
    expect(JSON.parse(preview.getAttribute('data-inputs')!)).toMatchObject({
      characterId: 'iris',
      profileId: 'world',
      poseId: 'rest',
      expressionId: 'neutral',
      framing: 'head',
      sampleTimeMs: 0,
    });
    await waitFor(() =>
      expect(mockSetFocusedPreviewSampleTime).toHaveBeenCalledWith(
        7,
        expect.any(Number),
        150,
        undefined,
        undefined,
        undefined,
        expect.objectContaining({ rms: 0.4, continuous: false }),
      ),
    );

    mockSetFocusedPreviewSampleTime.mockClear();
    rerender(
      <CharacterAuditionPicker
        ownerTabId="tab:asset-detail:assets:voice-1"
        project={project}
        position={{
          timeMs: 166,
          viewStartMs: 0,
          viewEndMs: 1000,
          rms: 0.5,
          playing: true,
          recording: null,
          contentHash: null,
          seek,
        }}
        track={track}
      />,
    );
    await waitFor(() =>
      expect(mockSetFocusedPreviewSampleTime).toHaveBeenCalledWith(
        7,
        expect.any(Number),
        166,
        undefined,
        undefined,
        undefined,
        expect.objectContaining({ rms: 0.5, continuous: true }),
      ),
    );
  });
});
