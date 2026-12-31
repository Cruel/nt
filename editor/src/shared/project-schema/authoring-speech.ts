import { z } from 'zod';
import { entityIdSchema } from './authoring-common';
import { localeIdSchema } from './authoring-localization';
import { nativeOperation } from './native-schema-operations';

/** The largest recording that host preparation accepts, in milliseconds. */
export const speechMaxDurationMs = 24 * 60 * 60 * 1000;

export const speechFingerprintSchema = z.string().regex(/^xxh3-128:[0-9a-f]{32}$/);

export const speechRecordingSchema = z
  .object({
    fingerprint: speechFingerprintSchema,
    durationMs: z.number().int().min(1).max(speechMaxDurationMs),
  })
  .strict();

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
    /** Present only on a stale track, made for another recording than the sidecar's. */
    recording: speechRecordingSchema.optional(),
    markers: z.array(revealTimingMarkerSchema).min(2).max(65_536),
  })
  .strict();

/** The canonical mouth shapes, in the order of their IDs in prepared speech data. */
export const visemeNames = [
  'sil',
  'PP',
  'FF',
  'TH',
  'DD',
  'kk',
  'CH',
  'SS',
  'nn',
  'RR',
  'aa',
  'E',
  'ih',
  'oh',
  'ou',
] as const;

export type Viseme = (typeof visemeNames)[number];

export const visemeTrackMaxKeyframes = 32_768;

const visemeWeightSchema = z.number().gt(0).max(1).optional();

/** Absent visemes have weight zero. */
export const visemeWeightsSchema = z
  .object({
    sil: visemeWeightSchema,
    PP: visemeWeightSchema,
    FF: visemeWeightSchema,
    TH: visemeWeightSchema,
    DD: visemeWeightSchema,
    kk: visemeWeightSchema,
    CH: visemeWeightSchema,
    SS: visemeWeightSchema,
    nn: visemeWeightSchema,
    RR: visemeWeightSchema,
    aa: visemeWeightSchema,
    E: visemeWeightSchema,
    ih: visemeWeightSchema,
    oh: visemeWeightSchema,
    ou: visemeWeightSchema,
  } satisfies Record<Viseme, typeof visemeWeightSchema>)
  .strict();

export const visemeKeyframeSchema = z
  .object({
    timeMs: z.number().int().min(0).max(speechMaxDurationMs),
    weights: visemeWeightsSchema,
    locked: z.literal(true).optional(),
  })
  .strict();

export const visemeTrackSchema = z
  .object({
    /** The tool that made the track. */
    generator: z.string().min(1).max(128),
    /** Present only on a stale track, made for another recording than the sidecar's. */
    recording: speechRecordingSchema.optional(),
    keyframes: z.array(visemeKeyframeSchema).min(1).max(visemeTrackMaxKeyframes),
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
      recording: speechRecordingSchema,
      revealTimingTracks: z.array(revealTimingTrackSchema).max(4096),
      visemeTrack: visemeTrackSchema.optional(),
    })
    .strict()
    .superRefine((sidecar, context) => {
      const issue = (path: (string | number)[], message: string) =>
        context.addIssue({ code: 'custom', path, message });
      const recordingDuration = (
        track: { recording?: SpeechRecording },
        path: (string | number)[],
      ) => {
        if (track.recording?.fingerprint === sidecar.recording.fingerprint)
          issue(
            [...path, 'recording'],
            "Name a recording only when it differs from the sidecar's.",
          );
        return (track.recording ?? sidecar.recording).durationMs;
      };
      if (sidecar.visemeTrack) {
        const duration = recordingDuration(sidecar.visemeTrack, ['visemeTrack']);
        sidecar.visemeTrack.keyframes.forEach((keyframe, at, keyframes) => {
          const path = ['visemeTrack', 'keyframes', at, 'timeMs'];
          if (keyframe.timeMs > duration)
            issue(path, 'A keyframe is after the end of the recording.');
          if (at > 0 && keyframe.timeMs <= keyframes[at - 1].timeMs)
            issue(path, 'Keyframe times must increase.');
        });
      }
      const identities = new Set<string>();
      sidecar.revealTimingTracks.forEach((track, index) => {
        const path = ['revealTimingTracks', index];
        const duration = recordingDuration(track, path);
        const identity = JSON.stringify([
          track.dialogue,
          track.line,
          track.voiceCue,
          track.textLocale,
        ]);
        if (identities.has(identity))
          issue(path, 'Two timing tracks have the same Dialogue, Line, Voice Cue and locale.');
        identities.add(identity);
        track.markers.forEach((marker, at) => {
          const previous = track.markers[at - 1];
          if (marker.timeMs > duration)
            issue(
              [...path, 'markers', at, 'timeMs'],
              'A marker is after the end of the recording.',
            );
          if (
            previous &&
            (marker.timeMs < previous.timeMs ||
              marker.grapheme < previous.grapheme ||
              (marker.timeMs === previous.timeMs && marker.grapheme === previous.grapheme))
          )
            issue(
              [...path, 'markers', at],
              'Marker times and graphemes cannot decrease, and one of them must advance.',
            );
        });
      });
    }),
);

export type SpeechRecording = z.infer<typeof speechRecordingSchema>;
export type VisemeKeyframe = z.infer<typeof visemeKeyframeSchema>;
export type VisemeTrack = z.infer<typeof visemeTrackSchema>;
export type RevealTimingMarker = z.infer<typeof revealTimingMarkerSchema>;
export type RevealTimingTrack = z.infer<typeof revealTimingTrackSchema>;
export type SpeechSidecar = z.infer<typeof speechSidecarSchema>;

export const speechTrackKeySchema = z
  .object({
    dialogue: entityIdSchema,
    line: entityIdSchema,
    voiceCue: entityIdSchema,
    textLocale: localeIdSchema,
  })
  .strict();
export type SpeechTrackKey = z.infer<typeof speechTrackKeySchema>;

/** The native Project Session owner of one sidecar, `speech/<audio-asset-id>`. */
export function isSpeechOwner(owner: string): boolean {
  return /^speech\/[a-z][a-z0-9-]*$/u.test(owner);
}

export const speechSidecarPath = (audioAssetId: string) => `speech/${audioAssetId}.json`;
