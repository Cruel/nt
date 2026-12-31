import { describe, expect, it } from 'vite-plus/test';
import {
  speechSidecarSchema,
  visemeNames,
  visemeWeightsSchema,
  type SpeechSidecar,
  type VisemeTrack,
} from '../../shared/project-schema/authoring-speech';

const fingerprint = `xxh3-128:${'a'.repeat(32)}`;
const sidecar = (): SpeechSidecar => ({
  recording: { fingerprint, durationMs: 1000 },
  revealTimingTracks: [
    {
      dialogue: 'talk',
      line: 'line',
      voiceCue: 'voice',
      textLocale: 'en',
      displayFingerprint: fingerprint,
      spokenFingerprint: fingerprint,
      markers: [
        { timeMs: 0, grapheme: 0 },
        { timeMs: 400, grapheme: 5, locked: true },
        { timeMs: 1000, grapheme: 5 },
      ],
    },
  ],
});

const other = `xxh3-128:${'b'.repeat(32)}`;
const withVisemes = (): SpeechSidecar & { visemeTrack: VisemeTrack } => ({
  ...sidecar(),
  visemeTrack: {
    generator: 'manual',
    keyframes: [
      { timeMs: 0, weights: { sil: 1 } },
      { timeMs: 1000, weights: { aa: 0.5, ou: 0.25 }, locked: true },
    ],
  },
});

describe('Speech Sidecar', () => {
  it('accepts sparse markers with holds and bursts', () => {
    expect(speechSidecarSchema.parse(sidecar())).toEqual(sidecar());
  });

  it('lists the canonical visemes in the order of their weights', () => {
    expect(Object.keys(visemeWeightsSchema.shape)).toEqual(visemeNames);
  });

  it('accepts visemes and tracks kept from a former recording', () => {
    const value = withVisemes();
    value.revealTimingTracks[0].recording = { fingerprint: other, durationMs: 1000 };
    value.recording.durationMs = 900;
    value.visemeTrack.keyframes[1].timeMs = 900;
    expect(speechSidecarSchema.parse(value)).toEqual(value);
  });

  it.each<[string, (value: ReturnType<typeof withVisemes>) => unknown]>([
    ['no keyframes', (value) => (value.visemeTrack.keyframes = [])],
    ['a repeated time', (value) => (value.visemeTrack.keyframes[1].timeMs = 0)],
    ['a keyframe past the end', (value) => (value.visemeTrack.keyframes[1].timeMs = 1001)],
    ['a zero weight', (value) => (value.visemeTrack.keyframes[0].weights.sil = 0)],
    ['a weight above one', (value) => (value.visemeTrack.keyframes[0].weights.sil = 1.1)],
    [
      'an unknown viseme',
      (value) => Object.assign(value.visemeTrack.keyframes[0].weights, { x: 1 }),
    ],
    [
      'the present recording named as a former one',
      (value) => (value.visemeTrack.recording = { ...value.recording }),
    ],
    [
      'too many keyframes',
      (value) =>
        Object.assign(value, {
          recording: { fingerprint, durationMs: 100_000 },
          visemeTrack: {
            generator: 'x',
            keyframes: Array.from({ length: 32_769 }, (_, timeMs) => ({ timeMs, weights: {} })),
          },
        }),
    ],
  ])('rejects visemes with %s', (_name, change) => {
    const value = withVisemes();
    change(value);
    expect(speechSidecarSchema.safeParse(value).success).toBe(false);
  });

  it.each<[string, (value: SpeechSidecar) => unknown]>([
    ['an unknown field', (value) => Object.assign(value, { schemaVersion: 1 })],
    ['another fingerprint kind', (value) => (value.recording.fingerprint = 'sha256:00')],
    ['a repeated track', (value) => value.revealTimingTracks.push(value.revealTimingTracks[0])],
    ['a marker past the end', (value) => (value.recording.durationMs = 999)],
    ['time going back', (value) => (value.revealTimingTracks[0].markers[0].timeMs = 401)],
    ['text going back', (value) => (value.revealTimingTracks[0].markers[0].grapheme = 6)],
    ['a repeated marker', (value) => (value.revealTimingTracks[0].markers[2].timeMs = 400)],
  ])('rejects %s', (_name, change) => {
    const value = sidecar();
    change(value);
    expect(speechSidecarSchema.safeParse(value).success).toBe(false);
  });
});
