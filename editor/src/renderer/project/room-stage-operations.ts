import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { entityIdSchema } from '../../shared/project-schema/authoring-common';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import { parseRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  normalizeInlineStage,
  roomStageSlotId,
  stageDataSchema,
} from '../../shared/project-schema/authoring-spatial';
import type { EntityOperationResult } from './entity-operations';
import { preserveStructuredMessageIdentityPatches } from './structured-message-operations';

export interface ExtractInlineStagePayload {
  roomId: string;
  slotId: string;
  stageId: string;
}

/** One structural proposal; the command bus persists all owners in the
 * shared native workspace transaction, including localization identity moves. */
export function extractInlineStagePatches(
  document: unknown,
  payload: ExtractInlineStagePayload,
): EntityOperationResult {
  const reject = (message: string, path?: string): EntityOperationResult => ({
    patches: [],
    diagnostics: [{ severity: 'error', message, path }],
  });
  if (!isAuthoringProjectView(document)) return reject('No admitted Project.');
  const { roomId, slotId, stageId } = payload;
  const roomPath = buildJsonPointer(['rooms', roomId]);
  const stagePath = buildJsonPointer(['stages', stageId]);
  const room = document.rooms[roomId];
  const data = room && parseRoomData(room.data);
  if (!data?.stages || room.archetype)
    return reject('Extraction requires a directly authored Room Stage stack.', roomPath);
  if (!entityIdSchema.safeParse(stageId).success)
    return reject('Invalid standalone Stage ID.', stagePath);
  if (Object.hasOwn(document.stages, stageId))
    return reject(`Stage '${stageId}' already exists.`, stagePath);
  const matches = data.stages.flatMap((mount, index) =>
    roomStageSlotId(mount) === slotId ? [{ mount, index }] : [],
  );
  if (matches.length !== 1 || !('inline' in matches[0]!.mount))
    return reject('Extraction requires one valid inline Stage mount.', roomPath);
  const { mount, index } = matches[0]!;
  if (!('inline' in mount)) return reject('Mount is not inline.', roomPath);
  let stage;
  try {
    stage = stageDataSchema.parse(normalizeInlineStage(mount.inline));
  } catch (reason) {
    return reject(String(reason), roomPath);
  }
  const { inline: _inline, ...policy } = mount;
  const mounts = [...data.stages];
  // Slot, node paths, camera and Room claims retain their identities. Only
  // the physical Stage definition owner changes.
  mounts[index] = { ...policy, slotId, stage: { $ref: { collection: 'stages', id: stageId } } };
  const messages = preserveStructuredMessageIdentityPatches(document, [
    {
      fromPrefix: `${roomPath}/data/stages/@${slotId}/inline/nodes`,
      toPrefix: `${stagePath}/data/nodes`,
    },
  ]);
  if (messages.conflict) return reject(messages.conflict.message, messages.conflict.path);
  return {
    patches: [
      {
        op: 'add',
        path: stagePath,
        value: toJsonValue({ id: stageId, label: stageId, data: stage }),
      },
      // The native record API accepts field replacements, not root replacements.
      // The structural command separately guards the entire Room owner.
      {
        op: 'replace',
        path: `${roomPath}/data/stages`,
        value: toJsonValue(mounts),
      },
      ...messages.patches,
    ],
    affectedPaths: [roomPath, stagePath, ...messages.affectedPaths],
    diagnostics: [],
  };
}
