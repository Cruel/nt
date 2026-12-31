import { z } from 'zod';
import { entityIdSchema } from './authoring-common';
import { localeIdSchema } from './authoring-localization';
import { nativeOperation } from './native-schema-operations';

/** The largest recording that host preparation accepts, in milliseconds. */
export const speechMaxDurationMs = 24 * 60 * 60 * 1000;

export const speechFingerprintSchema = z.string().regex(/^xxh3-128:[0-9a-f]{32}$/);

export const revealTimingMarkerSchema = z
  .object({
    timeMs: z.number().int().min(0).max(speechMaxDurationMs),
    grapheme: z.number().int().min(0).max(1_000_000),
    locked: z.literal(true).optional(),
  })
  .strict();

export const revealTimingTrackSchema = z
  .object({
    dialogue: entityIdSchema,
    line: entityIdSchema,
    voiceCue: entityIdSchema,
    textLocale: localeIdSchema,
    displayFingerprint: speechFingerprintSchema,
    spokenFingerprint: speechFingerprintSchema,
    markers: z.array(revealTimingMarkerSchema).min(2).max(65_536),
  })
  .strict();

/**
 * The document at `speech/<audio-asset-id>.json`, also used unchanged for import and export. It
 * follows the Project Workspace Format version and carries none of its own.
 */
export const speechSidecarSchema = nativeOperation(
  'speech.sidecar',
  z
    .object({
      recording: z
        .object({
          fingerprint: speechFingerprintSchema,
          durationMs: z.number().int().min(1).max(speechMaxDurationMs),
        })
        .strict(),
      revealTimingTracks: z.array(revealTimingTrackSchema).max(4096),
    })
    .strict()
    .superRefine((sidecar, context) => {
      const issue = (path: (string | number)[], message: string) =>
        context.addIssue({ code: 'custom', path: ['revealTimingTracks', ...path], message });
      const identities = new Set<string>();
      sidecar.revealTimingTracks.forEach((track, index) => {
        const identity = JSON.stringify([
          track.dialogue,
          track.line,
          track.voiceCue,
          track.textLocale,
        ]);
        if (identities.has(identity))
          issue([index], 'Two timing tracks have the same Dialogue, Line, Voice Cue and locale.');
        identities.add(identity);
        track.markers.forEach((marker, at) => {
          const previous = track.markers[at - 1];
          if (marker.timeMs > sidecar.recording.durationMs)
            issue([index, 'markers', at, 'timeMs'], 'A marker is after the end of the recording.');
          if (
            previous &&
            (marker.timeMs < previous.timeMs ||
              marker.grapheme < previous.grapheme ||
              (marker.timeMs === previous.timeMs && marker.grapheme === previous.grapheme))
          )
            issue(
              [index, 'markers', at],
              'Marker times and graphemes cannot decrease, and one of them must advance.',
            );
        });
      });
    }),
);

export type RevealTimingMarker = z.infer<typeof revealTimingMarkerSchema>;
export type RevealTimingTrack = z.infer<typeof revealTimingTrackSchema>;
export type SpeechSidecar = z.infer<typeof speechSidecarSchema>;

export const speechSidecarPath = (audioAssetId: string) => `speech/${audioAssetId}.json`;
