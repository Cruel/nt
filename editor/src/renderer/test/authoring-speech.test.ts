import { describe, expect, it } from 'vite-plus/test';
import {
  speechSidecarSchema,
  type SpeechSidecar,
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

describe('Speech Sidecar', () => {
  it('accepts sparse markers with holds and bursts', () => {
    expect(speechSidecarSchema.parse(sidecar())).toEqual(sidecar());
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
