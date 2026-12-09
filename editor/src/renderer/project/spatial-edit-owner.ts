import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import { entityIdSchema } from '../../shared/project-schema/authoring-common';
import type { StageData } from '../../shared/project-schema/authoring-spatial';
import { recordSaveUnitId } from './save-unit-registry';

/** Resolve the physical owner anew at each native command dispatch. A qualified
 * Stage ID is never a key in the standalone Stage collection. */
export function spatialEditOwner(
  project: AuthoringProject | null | undefined,
  collection: 'stages' | 'compositions',
  id: string,
) {
  if (!project) return null;
  if (collection === 'stages' && id.startsWith('room:')) {
    const parts = id.split(':');
    if (
      parts.length !== 3 ||
      !entityIdSchema.safeParse(parts[1]).success ||
      !entityIdSchema.safeParse(parts[2]).success
    )
      return null;
    const roomId = parts[1]!;
    const localId = parts[2]!;
    const room = project.rooms[roomId];
    if (!room || room.archetype) return null;
    const matches = (room.data.stages ?? []).flatMap((mount, index) =>
      'inline' in mount && mount.inline.id === localId ? [{ mount, index }] : [],
    );
    if (matches.length !== 1) return null;
    const { mount, index } = matches[0]!;
    const { id: _local, background: _background, ...fields } = mount.inline;
    // Generated shorthand nodes are not physical nodes. Never allow an index
    // from a synthesized camera/background to address an authored sibling.
    const data: StageData = { ...fields, kind: 'stage', continuity: 'room-local' };
    return {
      record: { id, label: `${room.label} / ${localId}`, data },
      dataPath: ['rooms', roomId, 'data', 'stages', String(index), 'inline'],
      saveUnitId: recordSaveUnitId('rooms', roomId),
      inline: true,
      inlineData: mount.inline,
    };
  }
  const record = project[collection][id];
  return record
    ? {
        record,
        dataPath: [collection, id, 'data'],
        saveUnitId: recordSaveUnitId(collection, id),
        inline: false,
        inlineData: undefined,
      }
    : null;
}

export function spatialEditSaveUnit(collection: 'stages' | 'compositions', id: string) {
  const parts = id.split(':');
  return collection === 'stages' && parts.length === 3 && parts[0] === 'room'
    ? recordSaveUnitId('rooms', parts[1]!)
    : recordSaveUnitId(collection, id);
}
