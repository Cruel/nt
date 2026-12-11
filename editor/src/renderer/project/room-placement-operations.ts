import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from './json-value';
import type { EntityOperationResult } from './entity-operations';
import { replaceRoomDataPatches } from './room-operations';
import { resolveGameplayInstanceRecord } from '../../shared/project-schema/authoring-archetypes';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import { parseRoomData, type RoomData } from '../../shared/project-schema/authoring-rooms';

function reject(message: string): EntityOperationResult {
  return { patches: [], diagnostics: [{ severity: 'error', message }] };
}

function effectiveRoom(
  document: Parameters<typeof resolveGameplayInstanceRecord>[0],
  roomId: string,
) {
  const record = document.rooms[roomId];
  return record
    ? parseRoomData(resolveGameplayInstanceRecord(document, 'room', record)?.data)
    : null;
}

type Mount = NonNullable<RoomData['stages']>[number];
type Claim = NonNullable<Mount['slotClaims']>[number];
type Occupant = NonNullable<Claim['occupants']>[number];

/** Geometry stays in the Stage; the Room owns only the semantic slot claims. */
function mapClaims(room: RoomData, update: (claim: Claim) => Claim): RoomData {
  return {
    ...room,
    stages: room.stages?.map((mount) =>
      mount.slotClaims ? { ...mount, slotClaims: mount.slotClaims.map(update) } : mount,
    ),
  };
}

function claims(room: RoomData): Claim[] {
  return (room.stages ?? []).flatMap((mount) => mount.slotClaims ?? []);
}

export function addInteractableOccurrencePatches(
  document: unknown,
  payload: {
    roomId: string;
    instanceId: string;
    occurrenceId: string;
    placementId: string;
    visible?: boolean;
  },
): EntityOperationResult {
  if (!isAuthoringProjectView(document))
    return reject('Current document is not a NovelTea project.');
  const room = effectiveRoom(document, payload.roomId);
  if (!room) return reject('Room record does not exist or is invalid.');
  const instance = document.interactableInstances[payload.instanceId];
  if (!instance) return reject('Interactable Instance does not exist.');
  if (instance.location.kind !== 'room' || instance.location.room.$ref.id !== payload.roomId)
    return reject('Interactable Instance must be semantically present in this Room.');
  const slots = claims(room);
  if (slots.filter((claim) => claim.placementId === payload.placementId).length !== 1)
    return reject('Room slot claim does not exist or is ambiguous.');
  if (slots.some((claim) => claim.occupants?.some((item) => item.id === payload.occurrenceId)))
    return reject('Room Interactable occurrence ID already exists.');
  const occupant: Occupant = {
    id: payload.occurrenceId,
    interactable: { $ref: { registry: 'interactableInstances', id: payload.instanceId } },
    condition: { kind: 'always' },
    visible: payload.visible ?? true,
  };
  return replaceRoomDataPatches(document, {
    roomId: payload.roomId,
    data: mapClaims(room, (claim) =>
      claim.placementId === payload.placementId
        ? { ...claim, occupants: [...(claim.occupants ?? []), occupant] }
        : claim,
    ),
  });
}

export function removeInteractableOccurrencePatches(
  document: unknown,
  payload: { roomId: string; occurrenceId: string },
): EntityOperationResult {
  if (!isAuthoringProjectView(document))
    return reject('Current document is not a NovelTea project.');
  const room = effectiveRoom(document, payload.roomId);
  if (
    !room ||
    !claims(room).some((claim) => claim.occupants?.some((item) => item.id === payload.occurrenceId))
  )
    return reject('Room Interactable occurrence does not exist.');
  return replaceRoomDataPatches(document, {
    roomId: payload.roomId,
    data: mapClaims(room, (claim) =>
      claim.occupants
        ? {
            ...claim,
            occupants: claim.occupants.filter((item) => item.id !== payload.occurrenceId),
          }
        : claim,
    ),
  });
}

function removeInstanceClaims(
  document: Parameters<typeof resolveGameplayInstanceRecord>[0],
  instanceId: string,
): EntityOperationResult {
  const patches: EntityOperationResult['patches'] = [];
  for (const roomId of Object.keys(document.rooms)) {
    const room = effectiveRoom(document, roomId);
    if (!room) return reject('Cannot inspect Room ' + roomId + ' for Interactable claims.');
    if (
      !claims(room).some((claim) =>
        claim.occupants?.some((item) => item.interactable.$ref.id === instanceId),
      )
    )
      continue;
    const result = replaceRoomDataPatches(document, {
      roomId,
      data: mapClaims(room, (claim) =>
        claim.occupants
          ? {
              ...claim,
              occupants: claim.occupants.filter((item) => item.interactable.$ref.id !== instanceId),
            }
          : claim,
      ),
    });
    if (result.diagnostics?.some((item) => item.severity === 'error')) return result;
    patches.push(...result.patches);
  }
  return { patches, affectedPaths: patches.map((patch) => patch.path) };
}

export function unplaceInteractableInstancePatches(
  document: unknown,
  payload: { instanceId: string },
): EntityOperationResult {
  if (!isAuthoringProjectView(document))
    return reject('Current document is not a NovelTea project.');
  const instance = document.interactableInstances[payload.instanceId];
  if (!instance) return reject('Interactable Instance does not exist.');
  const result = removeInstanceClaims(document, payload.instanceId);
  if (result.diagnostics?.some((item) => item.severity === 'error')) return result;
  const patches = [...result.patches];
  if (instance.location.kind !== 'unplaced')
    patches.unshift({
      op: 'replace',
      path: buildJsonPointer(['interactableInstances', payload.instanceId, 'location']),
      value: toJsonValue({ kind: 'unplaced' }),
    });
  return { patches, affectedPaths: patches.map((patch) => patch.path) };
}

export function destroyInteractableInstancePatches(
  document: unknown,
  payload: { instanceId: string },
): EntityOperationResult {
  if (!isAuthoringProjectView(document))
    return reject('Current document is not a NovelTea project.');
  if (!document.interactableInstances[payload.instanceId])
    return reject('Interactable Instance does not exist.');
  const contained = Object.entries(document.interactableInstances).find(([id, candidate]) => {
    if (id === payload.instanceId || candidate.location.kind !== 'inventory') return false;
    const owner = candidate.location.inventory.owner;
    return (
      (owner.kind === 'interactable' || owner.kind === 'interactable-feature') &&
      owner.interactable.$ref.id === payload.instanceId
    );
  });
  if (contained)
    return reject(
      `Interactable Instance '${payload.instanceId}' contains '${contained[0]}'; move or destroy contained Instances first.`,
    );
  const result = removeInstanceClaims(document, payload.instanceId);
  if (result.diagnostics?.some((item) => item.severity === 'error')) return result;
  const patches = [
    {
      op: 'remove' as const,
      path: buildJsonPointer(['interactableInstances', payload.instanceId]),
    },
    ...result.patches,
  ];
  return { patches, affectedPaths: patches.map((patch) => patch.path) };
}
