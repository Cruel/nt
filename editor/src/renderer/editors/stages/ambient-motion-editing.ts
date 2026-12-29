import {
  ambientMotionBindingFields,
  ambientMotionBindingTarget,
  MAX_AMBIENT_MOTION_ENTRIES,
  type AmbientMotionEntryData,
  type StageNodeData,
} from '../../../shared/project-schema/authoring-spatial';
import type { StageMotionTrackRef } from '../../../shared/project-schema/authoring-flow';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';

export interface AmbientTrackOption {
  /** Stable select value. */
  key: string;
  id: string;
  label: string;
  ref: StageMotionTrackRef;
}

export const ambientTrackKey = (ref: StageMotionTrackRef) =>
  ref.kind === 'inline' ? `inline:${ref.id}` : `record:${ref.track.$ref.id}`;

/** Tracks an entry can name: those of its owning record first, then the catalog. */
export function ambientTrackOptions(
  project: AuthoringProject | null | undefined,
  inlineTracks: readonly { id: string }[],
): AmbientTrackOption[] {
  const option = (ref: StageMotionTrackRef, id: string, label: string) => ({
    key: ambientTrackKey(ref),
    id,
    label,
    ref,
  });
  return [
    ...inlineTracks.map(({ id }) => option({ kind: 'inline', id }, id, id)),
    ...Object.values(project?.['motion-tracks'] ?? {})
      .map((record) =>
        option(
          { kind: 'record', track: { $ref: { collection: 'motion-tracks', id: record.id } } },
          record.id,
          record.label || record.id,
        ),
      )
      .sort((a, b) => a.label.localeCompare(b.label) || a.id.localeCompare(b.id)),
  ];
}

export function addAmbientEntry(
  entries: readonly AmbientMotionEntryData[],
  option: AmbientTrackOption,
): AmbientMotionEntryData[] {
  if (entries.length >= MAX_AMBIENT_MOTION_ENTRIES)
    throw new Error(`A Stage Node holds at most ${MAX_AMBIENT_MOTION_ENTRIES} ambient entries.`);
  const taken = new Set(entries.map((entry) => entry.id));
  let id = option.id;
  for (let suffix = 2; taken.has(id); ++suffix) id = `${option.id}-${suffix}`;
  return [...entries, { id, track: option.ref }];
}

/** Removes an entry together with the bindings that address it. */
export function removeAmbientEntry(
  node: Pick<StageNodeData, 'motion' | 'bindings'>,
  entryId: string,
): Pick<Partial<StageNodeData>, 'motion' | 'bindings'> {
  const motion = node.motion?.filter((entry) => entry.id !== entryId);
  const stale = new Set<string>(
    ambientMotionBindingFields.map((field) => ambientMotionBindingTarget(entryId, field)),
  );
  const bindings = Object.entries(node.bindings ?? {}).filter(([target]) => !stale.has(target));
  return {
    motion: motion?.length ? motion : undefined,
    ...(node.bindings && bindings.length !== Object.keys(node.bindings).length
      ? { bindings: bindings.length ? Object.fromEntries(bindings) : undefined }
      : {}),
  };
}

/** Removes every entry together with the bindings that address one. */
export function removeAmbientMotion(node: Pick<StageNodeData, 'motion' | 'bindings'>) {
  return (node.motion ?? []).reduce<Pick<Partial<StageNodeData>, 'motion' | 'bindings'>>(
    (patch, entry) => ({ ...patch, ...removeAmbientEntry({ ...node, ...patch }, entry.id) }),
    { motion: node.motion },
  );
}
