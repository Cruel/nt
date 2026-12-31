import { buildJsonPointer, hasJsonAtPointer } from '@/project/json-pointer';
import { toJsonValue, type JsonValue } from '@/project/json-value';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import type { EntityOperationDiagnostic } from './entity-operations';
import type { JsonPatchOperation } from './json-patch';

/** A Dialogue, one of its Lines, or one Voice Cue of a Line. */
export interface SpeechTrackIdentity {
  dialogue: string;
  line?: string;
  voiceCue?: string;
}

type SpeechProject = Pick<AuthoringProject, 'assets' | 'speech'>;
type SpeechPatches = { patches: JsonPatchOperation[]; diagnostics: EntityOperationDiagnostic[] };

function failed(message: string, path: string): SpeechPatches {
  return { patches: [], diagnostics: [{ severity: 'error', message, path }] };
}

const sidecarPath = (asset: string, ...rest: string[]) =>
  buildJsonPointer(['speech', asset, ...rest]);

/** Move the timing of a renamed identity in every recording. Only the name changes: fingerprints,
 * markers and locks stay, so current timing remains current. */
export function renameSpeechTracksPatches(
  project: SpeechProject,
  from: SpeechTrackIdentity,
  to: SpeechTrackIdentity,
): SpeechPatches {
  const patches: JsonPatchOperation[] = [];
  for (const [asset, sidecar] of Object.entries(project.speech ?? {})) {
    // Unsaved working content may still be incomplete.
    const tracks = Array.isArray(sidecar?.revealTimingTracks) ? sidecar.revealTimingTracks : [];
    const names = (identity: SpeechTrackIdentity) => (track: (typeof tracks)[number]) =>
      track.dialogue === identity.dialogue &&
      (identity.line === undefined || track.line === identity.line) &&
      (identity.voiceCue === undefined || track.voiceCue === identity.voiceCue);
    if (!tracks.some(names(from))) continue;
    // Nothing owns the new name yet, so these tracks are broken references. Joining them would
    // attach timing to words it was not made for.
    if (tracks.some(names(to)))
      return failed(
        `The Speech Sidecar of '${asset}' already has timing for the new ID. Repair or remove that timing first.`,
        sidecarPath(asset, 'revealTimingTracks'),
      );
    patches.push({
      op: 'replace',
      path: sidecarPath(asset, 'revealTimingTracks'),
      value: toJsonValue(tracks.map((track) => (names(from)(track) ? { ...track, ...to } : track))),
    });
  }
  return { patches, diagnostics: [] };
}

function unreadableSidecar(project: SpeechProject, asset: string): boolean {
  const data = project.assets[asset]?.data as { speechSidecar?: unknown } | undefined;
  return data?.speechSidecar === true && !project.speech?.[asset];
}

/** Move the sidecar of a renamed Audio Asset. */
export function moveSpeechSidecarPatches(
  project: SpeechProject,
  from: string,
  to: string,
): SpeechPatches {
  if (unreadableSidecar(project, from))
    return failed(
      `Asset '${from}' declares a Speech Sidecar that is missing or not valid. Repair it before renaming the Asset.`,
      buildJsonPointer(['assets', from, 'data', 'speechSidecar']),
    );
  const sidecar = project.speech?.[from];
  if (!sidecar) return { patches: [], diagnostics: [] };
  if (project.speech?.[to])
    return failed(`A Speech Sidecar for '${to}' already exists.`, sidecarPath(to));
  return {
    patches: [
      { op: 'add', path: sidecarPath(to), value: toJsonValue(sidecar) },
      { op: 'remove', path: sidecarPath(from) },
    ],
    diagnostics: [],
  };
}

export function removeSpeechSidecarPatches(
  document: JsonValue,
  asset: string,
): JsonPatchOperation[] {
  const path = sidecarPath(asset);
  return hasJsonAtPointer(document, path) ? [{ op: 'remove', path }] : [];
}
