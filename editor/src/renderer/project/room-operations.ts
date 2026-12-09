import { nativeFieldJsonPatches } from '@/commands/native-field-json-patches';
import { buildJsonPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { resolveGameplayInstanceRecord } from '../../shared/project-schema/authoring-archetypes';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import { parseRoomData } from '../../shared/project-schema/authoring-rooms';
import { overridesForGameplayInstanceEdit } from './archetype-operations';
import type { EntityOperationDiagnostic, EntityOperationResult } from './entity-operations';
import type { JsonPatchOperation } from './json-patch';
import { preserveStructuredMessageIdentityPatches } from './structured-message-operations';

export interface ReplaceRoomDataPayload {
  roomId: string;
  data: unknown;
}

function error(message: string, path?: string): EntityOperationDiagnostic {
  return { severity: 'error', message, path };
}

function pathForRoom(roomId: string) {
  return buildJsonPointer(['rooms', roomId]);
}

function pathForRoomData(roomId: string) {
  return buildJsonPointer(['rooms', roomId, 'data']);
}

function renamedSemanticIds(
  previous: readonly { id: string }[],
  next: readonly { id: string }[],
): Map<string, string> {
  const nextIds = new Set(next.map((item) => item.id));
  return new Map(
    previous.flatMap((item, index) => {
      const replacement = next[index];
      return replacement && replacement.id !== item.id && !nextIds.has(item.id)
        ? [[item.id, replacement.id] as const]
        : [];
    }),
  );
}

function escapeSemanticPathToken(value: string) {
  return value.replaceAll('~', '~0').replaceAll('/', '~1');
}

export function replaceRoomDataPatches(
  document: unknown,
  payload: ReplaceRoomDataPayload,
): EntityOperationResult {
  if (!isAuthoringProjectView(document))
    return { patches: [], diagnostics: [error('Current document is not a NovelTea project.')] };
  const record = document.rooms[payload.roomId];
  if (!record)
    return {
      patches: [],
      diagnostics: [error('Room record does not exist.', pathForRoom(payload.roomId))],
    };
  const incoming = parseRoomData(payload.data);
  if (!incoming)
    return {
      patches: [],
      diagnostics: [error('Room data is invalid.', pathForRoomData(payload.roomId))],
    };
  const previousRecord = resolveGameplayInstanceRecord(document, 'room', record) ?? record;
  const previous = parseRoomData(previousRecord.data);
  const data = incoming;
  const overrides = overridesForGameplayInstanceEdit(document, 'rooms', payload.roomId, {
    ...record,
    data,
  });
  if (overrides === null)
    return {
      patches: [],
      diagnostics: [error('Room Archetype configuration cannot be resolved.')],
    };
  const roomMessageBase = `/rooms/${escapeSemanticPathToken(payload.roomId)}/data`;
  const identityMoves = previous
    ? [
        ...[...renamedSemanticIds(previous.exits, data.exits)].map(([fromId, toId]) => ({
          fromPrefix: `${roomMessageBase}/exits/@${escapeSemanticPathToken(fromId)}`,
          toPrefix: `${roomMessageBase}/exits/@${escapeSemanticPathToken(toId)}`,
        })),
      ]
    : [];
  const messageIdentity = preserveStructuredMessageIdentityPatches(document, identityMoves);
  if (messageIdentity.conflict)
    return {
      patches: [],
      diagnostics: [error(messageIdentity.conflict.message, messageIdentity.conflict.path)],
    };

  const patches: JsonPatchOperation[] = [
    ...nativeFieldJsonPatches(
      toJsonValue(record.data),
      toJsonValue(data),
      pathForRoomData(payload.roomId),
    ),
    ...messageIdentity.patches,
  ];
  if (record.archetype)
    patches.push({
      op: Object.prototype.hasOwnProperty.call(record, 'archetypeOverrides') ? 'replace' : 'add',
      path: buildJsonPointer(['rooms', payload.roomId, 'archetypeOverrides']),
      value: toJsonValue(overrides),
    });

  return { patches, affectedPaths: patches.map((patch) => patch.path) };
}
